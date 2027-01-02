#pragma once

#include "aes_ctr.hpp"
#include "ncz_format.hpp"
#include "nsp_catalog.hpp"
#include "owned_fd.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <zstd.h>

namespace quickrop::update {

// Streams the exact NCA bytes an update entry contributes to NIM: either a
// plain extent inside the container, or an NCZ entry rebuilt from its zstd
// stream with the original section encryption restored.
class ContentStream {
public:
    ContentStream() = default;
    ~ContentStream() { close(); }
    ContentStream(const ContentStream&) = delete;
    ContentStream& operator=(const ContentStream&) = delete;

    // nca_size is the pinned NCA size on the wire.
    bool open(const std::string& path, const EntryLocation& location, std::uint64_t nca_size,
              std::string& error);
    void close();

    // Fills `out` with the next bytes of the NCA. False means fewer bytes
    // remain or the stream failed; error() describes the failure.
    bool read(std::span<std::uint8_t> out);
    // Confirms exactly nca_size bytes were produced and the entry was consumed.
    bool finish(std::string& error);

    // Why the stream failed, when it was opened.
    const std::string& error() const { return error_; }
    std::uint64_t produced() const { return produced_; }

private:
    bool read_file(std::uint64_t offset, std::span<std::uint8_t> out);
    bool open_ncz();
    bool produce_plain(std::uint8_t* out, std::size_t size);
    bool produce_solid(std::uint8_t* out, std::size_t size);
    bool produce_block(std::uint8_t* out, std::size_t size);
    bool begin_block();
    bool finish_block();
    bool read_compressed_input();
    bool drain_frame();
    bool drain_solid(std::string& error);
    void fail(std::string text);

    OwnedFd file_;
    EntryLocation location_{};
    std::uint64_t nca_size_ = 0;
    std::uint64_t produced_ = 0;
    std::string error_;

    NczHeader ncz_{};
    std::size_t span_index_ = 0;
    bool span_started_ = false;
    crypto::Aes128Ctr ctr_;

    ZSTD_DStream* dstream_ = nullptr;
    std::vector<std::uint8_t> input_;
    std::size_t input_pos_ = 0;
    std::size_t input_size_ = 0;
    std::uint64_t input_file_pos_ = 0;
    std::uint64_t stream_end_ = 0;
    bool frame_finished_ = false;

    std::uint64_t block_output_remaining_ = 0;
    std::uint64_t block_input_end_ = 0;
    std::uint32_t block_index_ = 0;
    bool block_active_ = false;
    bool block_compressed_ = false;
};

} // namespace quickrop::update
