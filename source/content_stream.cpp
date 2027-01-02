#include "content_stream.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>

namespace quickrop::update {
namespace {

constexpr std::size_t kInputChunk = 256 * 1024;
constexpr std::size_t kDrainChunk = 641;

std::uint64_t counter_block_index(std::uint64_t offset) { return offset >> 4; }

void encode_counter(const std::array<std::uint8_t, 16>& stored, std::uint64_t offset,
                    std::array<std::uint8_t, 16>& counter) {
    const std::uint64_t index = counter_block_index(offset);
    for (std::size_t i = 0; i < 8; ++i) counter[i] = stored[i];
    for (std::size_t i = 0; i < 8; ++i) {
        counter[8 + i] = static_cast<std::uint8_t>(index >> (56 - 8 * i));
    }
}

} // namespace

void ContentStream::close() {
    if (dstream_) {
        ZSTD_freeDStream(dstream_);
        dstream_ = nullptr;
    }
    ctr_.reset();
    file_.reset();
    location_ = {};
    nca_size_ = 0;
    produced_ = 0;
    error_.clear();
    ncz_ = {};
    span_index_ = 0;
    span_started_ = false;
    input_.clear();
    input_pos_ = 0;
    input_size_ = 0;
    input_file_pos_ = 0;
    stream_end_ = 0;
    frame_finished_ = false;
    block_output_remaining_ = 0;
    block_input_end_ = 0;
    block_index_ = 0;
    block_active_ = false;
    block_compressed_ = false;
}

void ContentStream::fail(std::string text) {
    if (error_.empty()) error_ = std::move(text);
}

bool ContentStream::read_file(std::uint64_t offset, std::span<std::uint8_t> out) {
    if (out.empty()) return true;
    if (lseek(file_.get(), static_cast<off_t>(offset), SEEK_SET) < 0) return false;
    std::size_t done = 0;
    while (done < out.size()) {
        const ssize_t got = ::read(file_.get(), out.data() + done, out.size() - done);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        done += static_cast<std::size_t>(got);
    }
    return true;
}

bool ContentStream::open(const std::string& path, const EntryLocation& location,
                         std::uint64_t nca_size, std::string& error) {
    close();
    error.clear();
    if (nca_size == 0) {
        error = "update content has no expected size";
        return false;
    }
    if (location.kind == EntryKind::Nca && location.stored_size != nca_size) {
        error = "plain NCA extent does not match the pinned NCA size";
        return false;
    }
    file_ = OwnedFd{::open(path.c_str(), O_RDONLY)};
    if (!file_) {
        error = "could not open the update container";
        return false;
    }
    struct stat status{};
    if (fstat(file_.get(), &status) != 0 || !S_ISREG(status.st_mode) || status.st_size < 0 ||
        location.offset > static_cast<std::uint64_t>(status.st_size) ||
        location.stored_size > static_cast<std::uint64_t>(status.st_size) - location.offset) {
        error = "update content extent exceeds the regular container file";
        close();
        return false;
    }
    location_ = location;
    nca_size_ = nca_size;
    produced_ = 0;
    if (location.kind == EntryKind::Ncz && !open_ncz()) {
        error = error_.empty() ? "invalid NCZ entry" : error_;
        close();
        return false;
    }
    return true;
}

bool ContentStream::open_ncz() {
    const NczReadAt reader = [this](std::uint64_t offset, std::span<std::uint8_t> out) {
        return read_file(offset, out);
    };
    std::string parse_error;
    if (!parse_ncz_header(reader, location_.offset, location_.stored_size, nca_size_, ncz_,
                          parse_error)) {
        error_ = parse_error.empty() ? "invalid NCZ entry" : parse_error;
        return false;
    }
    stream_end_ = location_.offset + location_.stored_size;
    dstream_ = ZSTD_createDStream();
    if (!dstream_) {
        error_ = "could not allocate the NCZ zstd decompressor";
        return false;
    }
    const std::size_t window = ZSTD_DCtx_setParameter(dstream_, ZSTD_d_windowLogMax,
                                                      kNczWindowLogMax);
    if (ZSTD_isError(window)) {
        error_ = std::string("could not bound the NCZ zstd window: ") +
                 ZSTD_getErrorName(window);
        return false;
    }
    const std::size_t init = ZSTD_initDStream(dstream_);
    if (ZSTD_isError(init)) {
        error_ = std::string("could not start the NCZ zstd stream: ") + ZSTD_getErrorName(init);
        return false;
    }
    input_.resize(kInputChunk);
    input_pos_ = 0;
    input_size_ = 0;
    input_file_pos_ = ncz_.stream_offset;
    frame_finished_ = false;
    if (ncz_.block) {
        block_index_ = 0;
        block_output_remaining_ = 0;
        block_input_end_ = input_file_pos_;
    }
    return true;
}

bool ContentStream::read(std::span<std::uint8_t> out) {
    if (!error_.empty()) return false;
    if (out.empty()) return true;
    if (produced_ > nca_size_ || out.size() > nca_size_ - produced_) {
        fail("read past the end of the update content");
        return false;
    }
    if (location_.kind == EntryKind::Nca) {
        if (!read_file(location_.offset + produced_, out)) {
            fail("could not read the update NCA bytes");
            return false;
        }
        produced_ += out.size();
        return true;
    }
    std::size_t pos = 0;
    while (pos < out.size()) {
        if (produced_ < kNczPreambleSize) {
            const std::size_t take = static_cast<std::size_t>(
                std::min<std::uint64_t>(out.size() - pos, kNczPreambleSize - produced_));
            if (!read_file(location_.offset + produced_, out.subspan(pos, take))) {
                fail("could not read the NCZ NCA prefix");
                return false;
            }
            produced_ += take;
            pos += take;
            continue;
        }
        if (span_index_ >= ncz_.spans.size()) {
            fail("NCZ sections ended before the NCA size");
            return false;
        }
        const NczSpan& span = ncz_.spans[span_index_];
        const std::uint64_t span_end = span.offset + span.size;
        if (produced_ < span.offset || produced_ >= span_end) {
            fail("NCZ section bookkeeping is inconsistent");
            return false;
        }
        if (!span_started_) {
            if (span.encrypted()) {
                std::array<std::uint8_t, 16> counter{};
                encode_counter(span.counter, span.offset, counter);
                if (!ctr_.init(span.key.data(), counter.data())) {
                    fail("could not initialize NCZ section decryption");
                    return false;
                }
            }
            span_started_ = true;
        }
        const std::size_t take = static_cast<std::size_t>(
            std::min<std::uint64_t>(out.size() - pos, span_end - produced_));
        if (!produce_plain(out.data() + pos, take)) return false;
        if (span.encrypted() && !ctr_.crypt(out.data() + pos, take)) {
            fail("could not restore NCZ section encryption");
            return false;
        }
        produced_ += take;
        pos += take;
        if (produced_ == span_end) {
            ++span_index_;
            span_started_ = false;
            ctr_.reset();
        }
    }
    return true;
}

bool ContentStream::produce_plain(std::uint8_t* out, std::size_t size) {
    return ncz_.block ? produce_block(out, size) : produce_solid(out, size);
}

bool ContentStream::read_compressed_input() {
    const std::uint64_t end = ncz_.block ? block_input_end_ : stream_end_;
    if (input_file_pos_ >= end) return false;
    const std::size_t want = static_cast<std::size_t>(
        std::min<std::uint64_t>(input_.size(), end - input_file_pos_));
    if (!read_file(input_file_pos_, std::span(input_).first(want))) {
        fail("could not read the NCZ zstd stream");
        return false;
    }
    input_file_pos_ += want;
    input_pos_ = 0;
    input_size_ = want;
    return true;
}

bool ContentStream::produce_solid(std::uint8_t* out, std::size_t size) {
    std::size_t done = 0;
    while (done < size) {
        if (frame_finished_) {
            fail("NCZ zstd stream ended before the NCA payload completed");
            return false;
        }
        if (input_pos_ == input_size_ && !read_compressed_input()) {
            if (!error_.empty()) return false;
        }
        ZSTD_inBuffer in{input_.data() + input_pos_, input_size_ - input_pos_, 0};
        ZSTD_outBuffer produced{out + done, size - done, 0};
        const std::size_t result = ZSTD_decompressStream(dstream_, &produced, &in);
        if (ZSTD_isError(result)) {
            fail(std::string("NCZ zstd stream is invalid: ") + ZSTD_getErrorName(result));
            return false;
        }
        input_pos_ += in.pos;
        done += produced.pos;
        if (result == 0) {
            if (input_pos_ != input_size_ || input_file_pos_ != stream_end_) {
                fail("NCZ zstd stream has trailing data");
                return false;
            }
            frame_finished_ = true;
            if (done < size) {
                fail("NCZ zstd stream ended before the NCA payload completed");
                return false;
            }
            break;
        }
        if (in.pos == 0 && produced.pos == 0) {
            fail("NCZ zstd stream is truncated");
            return false;
        }
    }
    return true;
}

bool ContentStream::begin_block() {
    const NczBlockHeader& block = *ncz_.block;
    if (block_index_ >= block.compressed_sizes.size()) {
        fail("NCZ block stream ended before the NCA payload completed");
        return false;
    }
    block_output_remaining_ = ncz_block_output_size(block, block_index_);
    block_input_end_ = input_file_pos_ + block.compressed_sizes[block_index_];
    block_compressed_ = block.compressed_sizes[block_index_] < block_output_remaining_;
    block_active_ = true;
    frame_finished_ = false;
    if (block_compressed_) {
        const std::size_t init = ZSTD_initDStream(dstream_);
        if (ZSTD_isError(init)) {
            fail(std::string("could not start an NCZ block: ") + ZSTD_getErrorName(init));
            return false;
        }
    }
    return true;
}

bool ContentStream::finish_block() {
    if (block_output_remaining_ != 0) {
        fail("NCZ block ended before its pinned output size");
        return false;
    }
    if (block_compressed_ && !drain_frame()) return false;
    if (input_pos_ != input_size_ || input_file_pos_ != block_input_end_) {
        fail("NCZ block has trailing data");
        return false;
    }
    ++block_index_;
    block_active_ = false;
    return true;
}

bool ContentStream::produce_block(std::uint8_t* out, std::size_t size) {
    std::size_t done = 0;
    while (done < size) {
        if (!block_active_ && !begin_block()) return false;
        if (block_output_remaining_ == 0) {
            if (!finish_block()) return false;
            continue;
        }
        const std::size_t take = static_cast<std::size_t>(
            std::min<std::uint64_t>(size - done, block_output_remaining_));
        if (block_compressed_) {
            if (frame_finished_) {
                fail("NCZ block ended before its pinned output size");
                return false;
            }
            ZSTD_inBuffer input{input_.data() + input_pos_, input_size_ - input_pos_, 0};
            if (input.size == 0 && read_compressed_input()) {
                input = {input_.data(), input_size_, 0};
            }
            ZSTD_outBuffer output{out + done, take, 0};
            const std::size_t status = ZSTD_decompressStream(dstream_, &output, &input);
            if (ZSTD_isError(status)) {
                fail(std::string("NCZ block is not valid zstd data: ") +
                     ZSTD_getErrorName(status));
                return false;
            }
            input_pos_ += input.pos;
            if (status == 0) frame_finished_ = true;
            if (output.pos == 0 && input.pos == 0) {
                fail("NCZ block stream ended before its payload completed");
                return false;
            }
            done += output.pos;
            block_output_remaining_ -= output.pos;
        } else {
            if (!read_file(input_file_pos_, {out + done, take})) {
                fail("could not read an NCZ raw block");
                return false;
            }
            input_file_pos_ += take;
            done += take;
            block_output_remaining_ -= take;
        }
    }
    return true;
}

bool ContentStream::drain_frame() {
    std::array<std::uint8_t, kDrainChunk> scratch{};
    while (!frame_finished_) {
        if (input_pos_ == input_size_ && !read_compressed_input() && !error_.empty()) {
            return false;
        }
        ZSTD_inBuffer input{input_.data() + input_pos_, input_size_ - input_pos_, 0};
        ZSTD_outBuffer output{scratch.data(), scratch.size(), 0};
        const std::size_t status = ZSTD_decompressStream(dstream_, &output, &input);
        if (ZSTD_isError(status)) {
            fail(std::string("NCZ zstd stream is invalid: ") + ZSTD_getErrorName(status));
            return false;
        }
        input_pos_ += input.pos;
        if (output.pos != 0) {
            fail("NCZ payload exceeds its pinned output size");
            return false;
        }
        if (status == 0) {
            frame_finished_ = true;
        } else if (input.pos == 0) {
            fail("NCZ zstd stream ended before its frame completed");
            return false;
        }
    }
    return true;
}

bool ContentStream::drain_solid(std::string& error) {
    if (!drain_frame()) {
        error = error_;
        return false;
    }
    if (input_pos_ != input_size_ || input_file_pos_ != stream_end_) {
        error = "NCZ zstd stream has trailing data";
        return false;
    }
    return true;
}

bool ContentStream::finish(std::string& error) {
    if (!error_.empty()) {
        error = error_;
        return false;
    }
    if (produced_ != nca_size_) {
        error = "update content ended after " + std::to_string(produced_) + " of " +
                std::to_string(nca_size_) + " bytes";
        return false;
    }
    if (location_.kind == EntryKind::Ncz) {
        if (span_index_ != ncz_.spans.size()) {
            error = "NCZ payload was not fully consumed";
            return false;
        }
        if (ncz_.block) {
            if (block_active_ && !finish_block()) {
                error = error_;
                return false;
            }
            if (block_index_ != ncz_.block->compressed_sizes.size() ||
                input_file_pos_ != stream_end_) {
                error = "NCZ block payload was not fully consumed";
                return false;
            }
        } else if (!drain_solid(error)) {
            return false;
        }
    }
    error.clear();
    return true;
}

} // namespace quickrop::update
