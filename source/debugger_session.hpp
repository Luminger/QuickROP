#pragma once

#include "quickrop_json.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace quickrop::debugger {

// The 1.18.12 transport (main 0x7101af8f00) drops reads spanning RakNet
// packets. A frame below this bound reduces, but cannot eliminate, splits.
inline constexpr size_t kMaxOutgoingFrame = 1440;

constexpr bool game_frame_trace_milestone(std::string_view message) {
    return message == "set breakpoints on scripts/APITests.js" ||
           message == "received StoppedEvent while awaiting response" ||
           (message.starts_with("sent request #") &&
            message.find(" stackTrace") != std::string_view::npos) ||
           (message.starts_with("received response #") &&
            message.find("to stackTrace") != std::string_view::npos) ||
           message.starts_with("stackTrace frame count=") ||
           message.starts_with("stackTrace frame[");
}

using Json = nlohmann::json;

class Transport {
public:
    virtual ~Transport() = default;
    virtual bool read_exact(std::span<uint8_t> bytes, std::string& error) = 0;
    virtual bool write_all(std::span<const uint8_t> bytes, std::string& error) = 0;
};

class Evaluator {
public:
    virtual ~Evaluator() = default;
    virtual bool evaluate(const std::string& expression, std::string& result,
                          std::string& error) = 0;
};

class Session final : public Evaluator {
public:
    using Trace = std::function<void(const std::string&)>;

    explicit Session(Transport& transport, Trace trace = {})
        : transport_(transport), trace_(std::move(trace)) {}

    bool send(const Json& value, std::string& error);
    Json receive(std::string& error);
    uint64_t begin_request(std::string_view command, const Json& args, std::string& error);
    Json await_response(uint64_t sequence, std::string& error);
    Json request(std::string_view command, const Json& args, std::string& error);
    Json wait_stopped(std::string& error);
    Json frames(std::string& error);
    bool legacy_breakpoints(std::string_view path, std::span<const uint32_t> lines,
                            std::string& error);
    bool evaluate(const std::string& expression, std::string& result,
                  std::string& error) override;
    void note(const std::string& message) const { trace(message); }

private:
    struct BufferedEvent {
        Json value;
        size_t frame_bytes;
    };

    bool buffer_event(Json value, std::string& error);
    void trace(const std::string& message) const;

    Transport& transport_;
    Trace trace_;
    std::string last_command_;
    std::string waiting_for_;
    uint64_t sequence_ = 0;
    size_t last_frame_bytes_ = 0;
    size_t buffered_bytes_ = 0;
    std::vector<BufferedEvent> events_;
};

}
