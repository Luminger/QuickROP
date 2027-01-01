#pragma once

#include <unistd.h>

#include <utility>

namespace quickrop {

class OwnedFd {
public:
    explicit OwnedFd(int fd = -1) noexcept : fd_(fd) {}
    ~OwnedFd() { reset(); }
    OwnedFd(const OwnedFd&) = delete;
    OwnedFd& operator=(const OwnedFd&) = delete;
    OwnedFd(OwnedFd&& other) noexcept : fd_(other.release()) {}
    OwnedFd& operator=(OwnedFd&& other) noexcept {
        if (this != &other) reset(other.release());
        return *this;
    }

    int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_ >= 0; }
    int release() noexcept { return std::exchange(fd_, -1); }
    bool close_checked() noexcept {
        if (fd_ < 0) return true;
        return close(release()) == 0;
    }
    void reset(int fd = -1) noexcept {
        if (fd == fd_) return;
        close_checked();
        fd_ = fd;
    }

private:
    int fd_;
};

template <typename Cleanup>
class SocketGroup {
public:
    explicit SocketGroup(Cleanup cleanup) : cleanup_(std::move(cleanup)) {}
    ~SocketGroup() {
        tcp_.reset();
        udp_.reset();
        cleanup_();
    }
    SocketGroup(const SocketGroup&) = delete;
    SocketGroup& operator=(const SocketGroup&) = delete;
    SocketGroup(SocketGroup&&) = delete;
    SocketGroup& operator=(SocketGroup&&) = delete;

    OwnedFd& tcp() noexcept { return tcp_; }
    OwnedFd& udp() noexcept { return udp_; }
    const OwnedFd& tcp() const noexcept { return tcp_; }
    const OwnedFd& udp() const noexcept { return udp_; }

private:
    Cleanup cleanup_;
    OwnedFd udp_;
    OwnedFd tcp_;
};

template <typename Cleanup>
SocketGroup(Cleanup) -> SocketGroup<Cleanup>;

} // namespace quickrop
