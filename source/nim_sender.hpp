#pragma once

#include "nim_completion.hpp"
#include "update_package.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <switch.h>

namespace quickrop::nim {

using LogCallback = std::function<void(const std::string&, bool)>;

class Sender {
public:
    Sender(const update::Package& package, const std::atomic<bool>& stage_cancel,
           LogCallback log);
    ~Sender();

    Sender(const Sender&) = delete;
    Sender& operator=(const Sender&) = delete;

    bool start(LdnIpv4Address local, LdnIpv4Address remote, std::string& error);
    void stop();
    bool finished() const { return completion_.finished(); }
    u64 bytes_sent() const { return bytes_sent_.load(); }
    std::string error() const;

private:
    void accept_clients(int listener, u32 remote_ip);
    void serve_client(int socket);
    void fail(const std::string& reason);
    // The NSP mapping capability is checked once, before the first content goes out.
    bool ensure_mapping_checked();

    const update::Package& package_;
    const std::atomic<bool>& stage_cancel_;
    LogCallback log_callback_;
    std::jthread worker_;
    std::atomic<bool> stop_{false};
    CompletionGate completion_;
    std::atomic<u64> bytes_sent_{0};
    mutable std::mutex mutex_;
    std::string error_;
    std::once_flag probe_once_;
    bool probe_ok_{false};
    std::string probe_error_;
};

} // namespace quickrop::nim
