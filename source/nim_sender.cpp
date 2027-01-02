#include "nim_sender.hpp"
#include "content_stream.hpp"
#include "nim_client_workers.hpp"
#include "nim_read_ahead.hpp"
#include "owned_fd.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace quickrop::nim {
namespace {

constexpr u32 kRequestMagic = 0x7152444c;
constexpr u32 kReplyMagic = 0x7352444c;
static_assert(sizeof(long) >= 8);
constexpr size_t kChunkBytes = 1024 * 1024;
constexpr u64 kTimeoutNs = 15'000'000'000ULL;

bool read_file_exact(int fd, u8* data, size_t size) {
    size_t done = 0;
    while (done < size) {
        const ssize_t count = read(fd, data + done, size - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        done += static_cast<size_t>(count);
    }
    return true;
}

u32 read32(const u8* p) {
    return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
}

u64 read64(const u8* p) {
    u64 value = 0;
    for (int i = 7; i >= 0; --i) value = (value << 8) | p[i];
    return value;
}

void write32(u8* p, u32 value) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<u8>(value >> (i * 8));
}

void write64(u8* p, u64 value) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<u8>(value >> (i * 8));
}

bool io_exact(int fd, u8* data, size_t size, bool sending,
              const std::atomic<bool>& cancel, const std::atomic<bool>& stop) {
    size_t done = 0;
    const u64 deadline = armTicksToNs(armGetSystemTick()) + kTimeoutNs;
    while (done < size && !cancel.load() && !stop.load() &&
           armTicksToNs(armGetSystemTick()) < deadline) {
#ifdef MSG_NOSIGNAL
        constexpr int send_flags = MSG_NOSIGNAL;
#else
        constexpr int send_flags = 0;
#endif
        const ssize_t count = sending ? send(fd, data + done, size - done, send_flags)
                                      : recv(fd, data + done, size - done, 0);
        if (count > 0) {
            done += static_cast<size_t>(count);
            continue;
        }
        if (count == 0) return false;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
        pollfd ready{fd, static_cast<short>(sending ? POLLOUT : POLLIN), 0};
        if (poll(&ready, 1, 250) < 0 && errno != EINTR) return false;
    }
    return done == size;
}

bool send_reply(int fd, u8 command, const u8* payload, size_t size,
                const std::atomic<bool>& cancel, const std::atomic<bool>& stop) {
    u8 header[16]{};
    write32(header, kReplyMagic);
    header[4] = command;
    write64(header + 8, size);
    if (!io_exact(fd, header, sizeof(header), true, cancel, stop)) return false;
    if (!size) return true;
    if (!payload) return false;
    std::vector<u8> copy(payload, payload + size);
    return io_exact(fd, copy.data(), copy.size(), true, cancel, stop);
}

bool send_content(int fd, const update::Package& package, const update::Content& content,
                  std::atomic<u64>& bytes_sent, const std::atomic<bool>& cancel,
                  const std::atomic<bool>& stop, const LogCallback& log) {
    OwnedFd file{open(package.path.c_str(), O_RDONLY)};
    if (!update::unchanged_file(package, file.get()) || content.size == 0) return false;
    update::ContentStream stream;
    std::string error;
    if (!stream.open(package.path,
                     {content.kind, content.offset, content.stored_size},
                     content.size, error)) {
        log("Could not open the update content: " + error, true);
        return false;
    }
    ReadAhead read_ahead(content.size, kChunkBytes, cancel, stop,
        [&](std::span<u8> output) {
            if (stream.read(output)) return true;
            if (!stream.error().empty()) {
                log("Update content stream failed: " + stream.error(), true);
            }
            return false;
        },
        [&] { return update::unchanged_file(package, file.get()); });
    u8 header[16]{};
    write32(header, kReplyMagic);
    header[4] = 2;
    write64(header + 8, content.size);
    if (!io_exact(fd, header, sizeof(header), true, cancel, stop)) return false;
    const u64 started_ns = armTicksToNs(armGetSystemTick());
    Sha256Context digest_context;
    sha256ContextCreate(&digest_context);
    u64 remaining = content.size;
    while (remaining && !cancel.load() && !stop.load()) {
        const std::span<u8> chunk = read_ahead.next();
        if (chunk.empty() || chunk.size() > remaining ||
            !io_exact(fd, chunk.data(), chunk.size(), true, cancel, stop)) return false;
        sha256ContextUpdate(&digest_context, chunk.data(), chunk.size());
        if (!read_ahead.consumed()) return false;
        remaining -= chunk.size();
        const u64 previous = bytes_sent.fetch_add(chunk.size());
        constexpr u64 kProgressBytes = 64ULL * 1024 * 1024;
        if (previous / kProgressBytes != (previous + chunk.size()) / kProgressBytes) {
            log("NIM transfer: " + std::to_string((previous + chunk.size()) / (1024 * 1024)) +
                    " MiB sent.", false);
        }
    }
    if (remaining || !read_ahead.finish() || !stream.finish(error) ||
        !update::unchanged_file(package, file.get())) {
        if (!error.empty()) log("Update content stream failed: " + error, true);
        return false;
    }
    unsigned char digest[SHA256_HASH_SIZE];
    sha256ContextGetHash(&digest_context, digest);
    if (std::memcmp(digest, content.sha256.data(), content.sha256.size()) != 0) {
        log("Update content did not match its pinned SHA-256 digest.", true);
        return false;
    }
    if (content.size >= 64ULL * 1024 * 1024) {
        const u64 elapsed_ms = std::max<u64>(1, (armTicksToNs(armGetSystemTick()) -
                                                   started_ns) / 1'000'000);
        const u64 speed_tenths = (content.size * 10'000) /
                                  ((1024ULL * 1024) * elapsed_ms);
        log("NIM content: " + std::to_string(content.size / (1024 * 1024)) + " MiB in " +
                std::to_string(elapsed_ms / 1000) + " s (" +
                std::to_string(speed_tenths / 10) + "." +
                std::to_string(speed_tenths % 10) + " MiB/s).", false);
    }
    return true;
}

bool send_ticket(int fd, const update::Package& package, const u8* rights,
                 const std::atomic<bool>& cancel, const std::atomic<bool>& stop) {
    if (package.ticket.size > 65536 || package.certificate.size > 65536 ||
        package.ticket.size < 0x2b0) return false;
    OwnedFd file{open(package.path.c_str(), O_RDONLY)};
    if (!update::unchanged_file(package, file.get())) return false;
    std::vector<u8> ticket(package.ticket.size);
    std::vector<u8> certificate(package.certificate.size);
    if (lseek(file.get(), static_cast<off_t>(package.ticket.offset), SEEK_SET) < 0 ||
        !read_file_exact(file.get(), ticket.data(), ticket.size()) ||
        std::memcmp(ticket.data() + 0x2a0, rights, 16) != 0 ||
        lseek(file.get(), static_cast<off_t>(package.certificate.offset), SEEK_SET) < 0 ||
        !read_file_exact(file.get(), certificate.data(), certificate.size()) ||
        !update::unchanged_file(package, file.get())) {
        return false;
    }
    std::vector<u8> payload(8 + ticket.size() + certificate.size());
    write32(payload.data(), static_cast<u32>(ticket.size()));
    write32(payload.data() + 4, static_cast<u32>(certificate.size()));
    std::memcpy(payload.data() + 8, ticket.data(), ticket.size());
    std::memcpy(payload.data() + 8 + ticket.size(), certificate.data(), certificate.size());
    return send_reply(fd, 3, payload.data(), payload.size(), cancel, stop);
}

} // namespace

Sender::Sender(const update::Package& package, const std::atomic<bool>& stage_cancel,
               LogCallback log)
    : package_(package), stage_cancel_(stage_cancel), log_callback_(std::move(log)) {}

Sender::~Sender() { stop(); }

bool Sender::start(LdnIpv4Address local, LdnIpv4Address remote, std::string& error) {
    OwnedFd listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    if (!listener) {
        error = "Could not open NIM TCP listener.";
        return false;
    }
    int reuse = 1;
    if (setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0) {
        error = "Could not set NIM listener socket options.";
        return false;
    }
    sockaddr_in bind_address{};
    bind_address.sin_family = AF_INET;
    bind_address.sin_addr.s_addr = htonl(local.addr);
    bind_address.sin_port = htons(55556);
    if (bind(listener.get(), reinterpret_cast<sockaddr*>(&bind_address),
             sizeof(bind_address)) != 0 || listen(listener.get(), 4) != 0) {
        error = "Cannot listen on LDN port 55556 for NIM downloads.";
        return false;
    }
    worker_ = std::jthread([this, listener = std::move(listener), remote]() {
        accept_clients(listener.get(), htonl(remote.addr));
    });
    return true;
}

void Sender::stop() {
    stop_.store(true);
    if (worker_.joinable()) worker_.join();
}

std::string Sender::error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

void Sender::fail(const std::string& reason) {
    completion_.fail();
    std::lock_guard<std::mutex> lock(mutex_);
    if (error_.empty()) error_ = reason;
}

void Sender::accept_clients(int listener, u32 remote_ip) {
    ClientWorkers clients;
    while (!stop_.load() && !stage_cancel_.load() && !completion_.finished() &&
           !completion_.failed()) {
        clients.active();
        pollfd ready{listener, POLLIN, 0};
        const int signaled = poll(&ready, 1, 250);
        if (signaled < 0 && errno != EINTR) {
            fail("NIM listener failed while waiting for the receiver.");
            break;
        }
        if (signaled <= 0) continue;
        sockaddr_in peer{};
        socklen_t length = sizeof(peer);
        OwnedFd client{accept(listener, reinterpret_cast<sockaddr*>(&peer), &length)};
        if (!client || peer.sin_addr.s_addr != remote_ip ||
            clients.active() >= ClientWorkers::kMaxActive) continue;
        const int flags = fcntl(client.get(), F_GETFL);
        if (flags < 0 || fcntl(client.get(), F_SETFL, flags | O_NONBLOCK) < 0) continue;
        int send_buffer = 0;
        socklen_t buffer_size = sizeof(send_buffer);
        if (getsockopt(client.get(), SOL_SOCKET, SO_SNDBUF, &send_buffer, &buffer_size) == 0 &&
            buffer_size == sizeof(send_buffer) && send_buffer > 0) {
            const int target = send_buffer_target_bytes(send_buffer);
            if (target > send_buffer) {
                setsockopt(client.get(), SOL_SOCKET, SO_SNDBUF, &target, sizeof(target));
            }
            buffer_size = sizeof(send_buffer);
            if (getsockopt(client.get(), SOL_SOCKET, SO_SNDBUF, &send_buffer,
                           &buffer_size) == 0 && buffer_size == sizeof(send_buffer) &&
                send_buffer > 0 && log_callback_) {
                log_callback_("NIM TCP send buffer: " + std::to_string(send_buffer / 1024) +
                      " KiB.", false);
            }
        }
        if (!clients.start([this, client = std::move(client)]() {
                serve_client(client.get());
            })) {
            fail("NIM could not start another receiver connection.");
            break;
        }
    }
}

bool Sender::ensure_mapping_checked() {
    // The NIM downloader requests each content piece (and re-requests across passes),
    // so this capability check runs exactly once and logs one line, not per request.
    std::call_once(probe_once_, [this] {
        std::unique_ptr<u8, decltype(&std::free)> scratch(
            static_cast<u8*>(std::aligned_alloc(0x1000, kChunkBytes)), &std::free);
        if (!scratch) {
            probe_error_ = "Could not allocate a page-aligned NSP transfer buffer.";
            return;
        }
        update::MappedNspProbe probe;
        std::string error;
        const size_t len = static_cast<size_t>(
            std::min<u64>(package_.verified_identity.size, kChunkBytes));
        if (!probe.open(package_.path, package_.verified_identity.size, error) ||
            !probe.check(0, {scratch.get(), len}, error)) {
            probe_error_ = error;
            return;
        }
        probe_ok_ = true;
        if (log_callback_) log_callback_("NIM NSP buffer accepted a mapped filesystem read.", false);
    });
    return probe_ok_;
}

void Sender::serve_client(int fd) {
    while (!stop_.load() && !stage_cancel_.load() && !completion_.finished() &&
           !completion_.failed()) {
        u8 header[16]{};
        if (!io_exact(fd, header, sizeof(header), false, stage_cancel_, stop_)) return;
        const u64 size = read64(header + 8);
        if (read32(header) != kRequestMagic || header[5] != 0 || header[6] != 0 ||
            header[7] != 0 || size > 24) {
            fail("NIM downloader sent an unsupported request header.");
            return;
        }
        std::array<u8, 24> body{};
        if (size && !io_exact(fd, body.data(), size, false, stage_cancel_, stop_)) return;
        const u8 command = header[4];
        if (command == 0 && size == 0) {
            if (!completion_.finish(bytes_sent_.load())) {
                fail("NIM finished before all requested content completed.");
            }
            return;
        }
        if (command == 1 && size == 16 &&
            std::memcmp(body.data(), package_.meta_key.data(), 13) == 0) {
            if (!send_reply(fd, command, package_.meta_info.data(), package_.meta_info.size(),
                            stage_cancel_, stop_)) return;
        } else if (command == 2 && size == 24) {
            const auto content_index = update::find_content_index(
                package_, std::span<const u8, 16>{body.data(), 16});
            if (!content_index || !completion_.begin_content()) {
                fail("NIM requested missing content or sent a late content request.");
                return;
            }
            if (!ensure_mapping_checked()) {
                fail(probe_error_);
                return;
            }
            const bool sent = send_content(fd, package_, package_.content[*content_index],
                                           bytes_sent_, stage_cancel_, stop_, log_callback_);
            completion_.end_content(sent);
            if (!sent) {
                fail("NIM NSP transfer failed before the requested content completed.");
                return;
            }
        } else if (command == 3 && size == 16) {
            if (!send_ticket(fd, package_, body.data(), stage_cancel_, stop_)) {
                fail("NIM requested an unknown ticket or certificate.");
                return;
            }
        } else if (command == 4 && size == 8) {
            if (!send_reply(fd, command, nullptr, 0, stage_cancel_, stop_)) return;
        } else {
            fail("NIM requested unsupported update metadata.");
            return;
        }
    }
}

} // namespace quickrop::nim
