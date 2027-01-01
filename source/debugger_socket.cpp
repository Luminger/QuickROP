#include "debugger_socket.hpp"

#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <thread>

namespace quickrop::debugger {

bool wait_closed(int fd, const std::atomic<bool>& cancel, std::chrono::milliseconds timeout) {
    if (fd < 0 || timeout <= std::chrono::milliseconds::zero()) return false;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!cancel.load() && std::chrono::steady_clock::now() < deadline) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        pollfd ready{fd, POLLIN, 0};
        const int signaled = poll(&ready, 1, static_cast<int>(
            std::clamp<int64_t>(remaining.count(), 0, 200)));
        if (signaled < 0 && errno == EINTR) continue;
        if (signaled < 0 || (ready.revents & (POLLERR | POLLNVAL))) return false;
        if (signaled == 0) continue;
        if (ready.revents & POLLHUP) return true;
        if (ready.revents & POLLIN) {
            uint8_t byte = 0;
            const ssize_t count = recv(fd, &byte, 1, MSG_PEEK);
            if (count == 0) return true;
            if (count < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
                return false;
            if (count > 0) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    return false;
}

bool SocketTransport::read_exact(std::span<uint8_t> bytes, std::string& error) {
    return transfer(bytes.data(), nullptr, bytes.size(), false, error);
}

bool SocketTransport::write_all(std::span<const uint8_t> bytes, std::string& error) {
    return transfer(nullptr, bytes.data(), bytes.size(), true, error);
}

void SocketTransport::record_transfer(bool sending, size_t requested, size_t completed,
                                      size_t syscalls, size_t short_writes) const {
    if (!options_.trace) return;
    options_.trace(std::string(sending ? "TCP write" : "TCP read") +
                    " requested=" + std::to_string(requested) +
                    " completed=" + std::to_string(completed) +
                    " syscalls=" + std::to_string(syscalls) +
                    " short_writes=" + std::to_string(short_writes));
}

void SocketTransport::capture_syscall(bool sending, uint64_t offset,
                                   std::span<const uint8_t> bytes) const {
    if (options_.wire && !bytes.empty()) options_.wire(sending, offset, bytes);
}

SocketTransport::Readiness SocketTransport::wait_ready(bool sending, std::string& error) const {
    // Poll on a short tick with no deadline: the transfer loop re-checks cancel between
    // ticks, so a wait ends only when the frame arrives, the socket closes, or cancel.
    pollfd ready{options_.fd, static_cast<short>(sending ? POLLOUT : POLLIN), 0};
    const int signaled = poll(&ready, 1, 250);
    const int poll_errno = errno;
    if (signaled < 0 && poll_errno == EINTR) return Readiness::Retry;
    if (signaled < 0 || (signaled > 0 && (ready.revents & POLLNVAL))) {
        error = "Minecraft debugger socket poll failed (errno=" +
                std::to_string(signaled < 0 ? poll_errno : 0) +
                ", revents=" + std::to_string(ready.revents) + ").";
        return Readiness::Failed;
    }
    return signaled == 0 ? Readiness::Retry : Readiness::Ready;
}

bool SocketTransport::transfer(uint8_t* output, const uint8_t* input, size_t count,
                               bool sending, std::string& error) {
    if (options_.fd < 0) {
        error = "Debugger socket transport is not configured.";
        return false;
    }
    size_t completed = 0;
    size_t syscalls = 0;
    size_t short_writes = 0;
    while (completed < count && !options_.cancel.load()) {
        const Readiness ready = wait_ready(sending, error);
        if (ready == Readiness::Failed) break;
        if (ready == Readiness::Retry) continue;
#ifdef MSG_NOSIGNAL
        constexpr int send_flags = MSG_NOSIGNAL;
#else
        constexpr int send_flags = 0;
#endif
        const size_t requested = count - completed;
        const ssize_t transferred = sending ?
            send(options_.fd, input + completed, requested, send_flags) :
            recv(options_.fd, output + completed, requested, 0);
        const int socket_errno = errno;
        ++syscalls;
        if (transferred > 0) {
            const size_t moved = static_cast<size_t>(transferred);
            const uint8_t* source = sending ? input + completed : output + completed;
            capture_syscall(sending, completed, {source, moved});
            if (sending && moved < requested) ++short_writes;
            completed += moved;
            continue;
        }
        if (transferred < 0 && (socket_errno == EAGAIN || socket_errno == EINTR)) continue;
        error = transferred == 0 ?
                (sending ? "Minecraft debugger closed during transfer" :
                           "Minecraft debugger closed while reading") :
                (sending ? "Minecraft debugger socket send failed" :
                           "Minecraft debugger socket read failed");
        error += " (" + std::string(transferred == 0 ? "EOF" : "socket error") +
                 ", errno=" + std::to_string(transferred == 0 ? 0 : socket_errno) + ").";
        break;
    }
    record_transfer(sending, count, completed, syscalls, short_writes);
    if (completed == count) return true;
    if (options_.cancel.load()) error = "Minecraft debugger session stopped.";
    return false;
}

}
