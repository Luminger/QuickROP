#pragma once

#include "debugger_session.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>

namespace quickrop::debugger {

using WireCapture = std::function<void(bool sending, uint64_t offset,
                                       std::span<const uint8_t> bytes)>;

// The transport has no read deadline: each debugger read waits until its frame
// arrives, the socket closes, or the operator cancels. The cancel flag is the only
// way out of a wait, so a human may take any amount of time to run the chat commands.
struct SocketIoOptions {
    int fd;
    const std::atomic<bool>& cancel;
    std::function<void(const std::string&)> trace;
    WireCapture wire;
};

class SocketTransport final : public Transport {
public:
    explicit SocketTransport(SocketIoOptions options) : options_(std::move(options)) {}

    bool read_exact(std::span<uint8_t> bytes, std::string& error) override;
    bool write_all(std::span<const uint8_t> bytes, std::string& error) override;

private:
    enum class Readiness { Ready, Retry, Failed };

    Readiness wait_ready(bool sending, std::string& error) const;
    bool transfer(uint8_t* output, const uint8_t* input, size_t count, bool sending,
                  std::string& error);
    void record_transfer(bool sending, size_t requested, size_t completed,
                         size_t syscalls, size_t short_writes) const;
    void capture_syscall(bool sending, uint64_t offset, std::span<const uint8_t> bytes) const;

    SocketIoOptions options_;
};

bool wait_closed(int fd, const std::atomic<bool>& cancel, std::chrono::milliseconds timeout);

class MinecraftProtocol {
public:
    explicit MinecraftProtocol(SocketIoOptions options, Session::Trace trace = {})
        : transport_(std::move(options)), session_(transport_, std::move(trace)) {}
    MinecraftProtocol(const MinecraftProtocol&) = delete;
    MinecraftProtocol& operator=(const MinecraftProtocol&) = delete;
    MinecraftProtocol(MinecraftProtocol&&) = delete;
    MinecraftProtocol& operator=(MinecraftProtocol&&) = delete;

    Session& session() noexcept { return session_; }

private:
    SocketTransport transport_;
    Session session_;
};

}
