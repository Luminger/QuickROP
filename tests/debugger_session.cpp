#include "debugger_session.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

class FakeTransport final : public quickrop::debugger::Transport {
public:
    bool read_exact(std::span<uint8_t> bytes, std::string& error) override {
        if (bytes.size() > incoming.size() - offset) {
            error = "No more debugger bytes.";
            return false;
        }
        std::copy_n(incoming.data() + offset, bytes.size(), bytes.data());
        offset += bytes.size();
        return true;
    }

    bool write_all(std::span<const uint8_t> bytes, std::string&) override {
        outgoing.insert(outgoing.end(), bytes.begin(), bytes.end());
        return true;
    }

    void inject(const std::string& body) {
        const uint32_t length = static_cast<uint32_t>(body.size() + 1);
        char header[10]{};
        std::snprintf(header, sizeof(header), "%08x\n", length);
        incoming.insert(incoming.end(), header, header + 9);
        incoming.insert(incoming.end(), body.begin(), body.end());
        incoming.push_back('\n');
    }

    std::vector<uint8_t> incoming;
    std::vector<uint8_t> outgoing;
    size_t offset = 0;
};

bool check_session() {
    FakeTransport transport;
    transport.inject(R"({"type":"event","event":{"type":"StoppedEvent"}})");
    transport.inject(R"({"type":"response","request_seq":1,"body":[{"id":0,"filename":"scripts/APITests.js","line":574}]})");
    transport.inject(R"({"type":"response","request_seq":2,"body":{"result":"42"}})");
    std::vector<std::string> traces;
    quickrop::debugger::Session session(transport, [&](const std::string& line) {
        traces.push_back(line);
    });
    std::string error;
    const std::array<uint32_t, 4> lines{574, 575, 613, 614};
    if (!session.legacy_breakpoints("scripts/APITests.js", lines, error)) return false;
    quickrop::debugger::Json args = quickrop::debugger::Json::object();
    const uint64_t pending = session.begin_request("stackTrace", args, error);
    if (pending != 1) return false;
    auto response = session.await_response(pending, error);
    const quickrop::JsonRef frames = response.is_object() ?
        quickrop::json_field(response, "body") : quickrop::JsonRef{};
    if (!frames || !frames->get().is_array() || frames->get().size() != 1) return false;
    if (!session.wait_stopped(error).is_object()) return false;
    std::string value;
    if (!session.evaluate("41+1", value, error) || value != "42") return false;
    const std::string wire(transport.outgoing.begin(), transport.outgoing.end());
    std::string trace;
    for (const auto& line : traces) trace += line + "\n";
    return wire.find("\"breakpoints\"") != std::string::npos &&
           wire.find("\"stackTrace\"") != std::string::npos &&
           wire.find("\"41+1\"") != std::string::npos &&
           wire.starts_with("000000") &&
           trace.find("response #1 to stackTrace") != std::string::npos &&
           trace.find("stackTrace frame count=1") != std::string::npos &&
           trace.find("frame[0] id=0 file=scripts/APITests.js line=574") != std::string::npos &&
           trace.find("StoppedEvent") != std::string::npos &&
           trace.find("paused-frame control, 4 bytes") != std::string::npos &&
           trace.find("41+1") == std::string::npos;
}

bool check_frame_redaction() {
    FakeTransport transport;
    transport.inject(R"({"type":"response","request_seq":1,"body":[{"id":0,"filename":"scripts/APITests.js","line":602},{"id":7,"filename":"secret=abc","line":12}]})");
    std::string trace;
    quickrop::debugger::Session session(transport, [&](const std::string& line) {
        trace += line + "\n";
    });
    std::string error;
    if (!session.frames(error).is_array()) return false;
    return trace.find("stackTrace frame count=2") != std::string::npos &&
           trace.find("frame[0] id=0 file=scripts/APITests.js line=602") != std::string::npos &&
           trace.find("frame[1] id=7 file=[redacted path] line=12") != std::string::npos &&
           trace.find("secret=abc") == std::string::npos;
}

bool check_trace_redacts_payload() {
    FakeTransport transport;
    transport.inject(R"({"type":"response","request_seq":1,"body":{"result":"3:198:398"}})");
    std::string trace;
    quickrop::debugger::Session session(transport, [&](const std::string& line) {
        trace += line + "\n";
    });
    std::string result;
    std::string error;
    if (!session.evaluate("__BEDROP_GUEST.writeBase64Chunk(\"QUJD\",0,3)",
                          result, error)) return false;
    return trace.find("payload chunk") != std::string::npos &&
           trace.find("QUJD") == std::string::npos;
}

bool check_rejected_response() {
    FakeTransport transport;
    transport.inject(R"({"type":"response","request_seq":1,"success":false,"error":{"code":41,"message":"invalid frame"}})");
    quickrop::debugger::Session session(transport);
    std::string result;
    std::string error;
    if (session.evaluate("41+1", result, error) ||
        error.find("code=41 message=invalid frame") == std::string::npos) return false;

    FakeTransport sensitive;
    sensitive.inject(R"json({"type":"response","request_seq":1,"success":false,"error":{"message":"__BEDROP_GUEST.writeBase64Chunk(secret)"}})json");
    quickrop::debugger::Session redacted(sensitive);
    error.clear();
    return !redacted.evaluate("41+1", result, error) &&
           error.find("message=[redacted]") != std::string::npos &&
           error.find("secret") == std::string::npos;
}

bool check_disconnect_context() {
    FakeTransport transport;
    quickrop::debugger::Session session(transport);
    std::string error;
    quickrop::debugger::Json args = quickrop::debugger::Json::object();
    const uint64_t pending = session.begin_request("stackTrace", args, error);
    if (pending != 1 || session.await_response(pending, error).is_object()) return false;
    return error.find("while waiting for response #1 to stackTrace") != std::string::npos;
}

bool check_terminated_event() {
    FakeTransport transport;
    transport.inject(R"({"type":"event","event":{"type":"terminated"}})");
    quickrop::debugger::Session session(transport);
    std::string result;
    std::string error;
    return !session.evaluate("41+1", result, error) &&
           error.find("terminated event") != std::string::npos &&
           error.find("response #1 to evaluate") != std::string::npos;
}

bool check_truncated_response() {
    FakeTransport transport;
    transport.inject(R"({"type":"response","request_seq":1,"body":{"result":"42"}})");
    transport.incoming.pop_back();
    quickrop::debugger::Session session(transport);
    std::string result;
    std::string error;
    return !session.evaluate("41+1", result, error) &&
           error.find("while reading response #1 to evaluate") != std::string::npos;
}

bool check_outgoing_packet_bound() {
    FakeTransport transport;
    quickrop::debugger::Session session(transport);
    std::string error;
    quickrop::debugger::Json args = {
        {"frameId", 0},
        {"expression", std::string(1440, 'x')},
    };
    if (session.begin_request("evaluate", args, error) != 0 ||
        error.find("packet bound") == std::string::npos || !transport.outgoing.empty()) {
        return false;
    }
    error.clear();
    args["expression"] = "41+1";
    if (session.begin_request("evaluate", args, error) != 1) return false;
    return !transport.outgoing.empty() &&
           transport.outgoing.size() <= quickrop::debugger::kMaxOutgoingFrame;
}

bool check_event_frame_bound() {
    FakeTransport transport;
    transport.inject("{\"type\":\"event\",\"padding\":\"" +
                     std::string(65 * 1024, 'x') + "\"}");
    quickrop::debugger::Session session(transport);
    quickrop::debugger::Json args = quickrop::debugger::Json::object();
    std::string error;
    const uint64_t pending = session.begin_request("stackTrace", args, error);
    return pending == 1 && !session.await_response(pending, error).is_object() &&
           error.find("byte or count limit") != std::string::npos;
}

bool check_event_queue_bound() {
    FakeTransport transport;
    const std::string event = "{\"type\":\"event\",\"padding\":\"" +
                              std::string(60'000, 'x') + "\"}";
    for (int i = 0; i < 36; ++i) transport.inject(event);
    quickrop::debugger::Session session(transport);
    quickrop::debugger::Json args = quickrop::debugger::Json::object();
    std::string error;
    const uint64_t pending = session.begin_request("stackTrace", args, error);
    return pending == 1 && !session.await_response(pending, error).is_object() &&
           error.find("byte or count limit") != std::string::npos;
}

bool check_event_budget_released() {
    FakeTransport transport;
    const std::string padding(60'000, 'x');
    transport.inject("{\"type\":\"event\",\"event\":{\"type\":\"StoppedEvent\"},"
                     "\"padding\":\"" + padding + "\"}");
    transport.inject(R"({"type":"response","request_seq":1,"body":[]})");
    for (int i = 0; i < 34; ++i) {
        transport.inject("{\"type\":\"event\",\"padding\":\"" + padding + "\"}");
    }
    transport.inject(R"({"type":"response","request_seq":2,"body":[]})");
    quickrop::debugger::Session session(transport);
    quickrop::debugger::Json args = quickrop::debugger::Json::object();
    std::string error;
    const uint64_t first = session.begin_request("stackTrace", args, error);
    if (first != 1 || !session.await_response(first, error).is_object() ||
        !session.wait_stopped(error).is_object()) {
        return false;
    }
    const uint64_t second = session.begin_request("stackTrace", args, error);
    return second == 2 && session.await_response(second, error).is_object();
}

bool check_json_structure_bound() {
    FakeTransport dense;
    std::string elements = "[";
    for (int i = 0; i < 9000; ++i) elements += "0,";
    elements += "0]";
    dense.inject("{\"type\":\"response\",\"body\":" + elements + "}");
    quickrop::debugger::Session dense_session(dense);
    std::string error;
    if (dense_session.receive(error).is_object() ||
        error.find("too many elements") == std::string::npos) return false;

    FakeTransport nested;
    nested.inject("{\"body\":" + std::string(129, '[') + "0" +
                  std::string(129, ']') + "}");
    quickrop::debugger::Session nested_session(nested);
    error.clear();
    if (nested_session.receive(error).is_object() || error.find("too deep") == std::string::npos) {
        return false;
    }

    FakeTransport quoted;
    quoted.inject("{\"type\":\"response\",\"body\":{\"result\":\"" +
                  std::string(9000, ',') + "\\\"[\\\"\"}}");
    quickrop::debugger::Session quoted_session(quoted);
    error.clear();
    return quoted_session.receive(error).is_object();
}

bool check_invalid() {
    FakeTransport transport;
    transport.incoming.assign({'f','f','f','f','f','f','f','f','\n'});
    quickrop::debugger::Session session(transport);
    std::string error;
    if (session.receive(error).is_object() || error.empty()) return false;
    error.clear();
    std::string result;
    if (session.evaluate("", result, error)) return false;
    return !error.empty();
}

}

TEST(DebuggerSession, JsonFieldUsesOptionalBorrowAndChecksIntegerRange) {
    const quickrop::Json document{{"name", "x"},
                                  {"large", std::numeric_limits<std::uint64_t>::max()}};
    const auto name = quickrop::json_field(document, "name");
    ASSERT_TRUE(name.has_value());
    EXPECT_TRUE(quickrop::json_string_equals(name, "x"));
    EXPECT_FALSE(quickrop::json_field(document, "missing").has_value());
    std::int64_t number = 0;
    EXPECT_FALSE(quickrop::json_integer(quickrop::json_field(document, "large"), number));
}

TEST(DebuggerSession, ManifestVersionIsBoundedTriplet) {
    const auto version = [](const quickrop::Json& value) {
        return quickrop::json_triplet_version(quickrop::JsonRef{std::cref(value)});
    };
    EXPECT_EQ(version(quickrop::Json::array({0, 1, 3})), "0.1.3");
    EXPECT_TRUE(version(quickrop::Json::array({0, 1})).empty());
    EXPECT_TRUE(version(quickrop::Json::array({0, 1, 3, 4})).empty());
    EXPECT_TRUE(version(quickrop::Json::array({0, -1, 3})).empty());
    EXPECT_TRUE(version(quickrop::Json::array({0, 65536, 3})).empty());
    EXPECT_TRUE(version(quickrop::Json::array({0, "1", 3})).empty());
    EXPECT_TRUE(version(quickrop::Json::array({0, 1.5, 3})).empty());
    EXPECT_TRUE(version(quickrop::Json{nullptr}).empty());
}

TEST(DebuggerSession, Session) {
    EXPECT_TRUE(check_session());
}

TEST(DebuggerSession, GameFrameTraceMilestones) {
    using quickrop::debugger::game_frame_trace_milestone;
    EXPECT_TRUE(game_frame_trace_milestone("set breakpoints on scripts/APITests.js"));
    EXPECT_TRUE(game_frame_trace_milestone("sent request #1 stackTrace"));
    EXPECT_TRUE(game_frame_trace_milestone("received StoppedEvent while awaiting response"));
    EXPECT_TRUE(game_frame_trace_milestone("received response #1 to stackTrace"));
    EXPECT_TRUE(game_frame_trace_milestone("stackTrace frame count=1"));
    EXPECT_TRUE(game_frame_trace_milestone(
        "stackTrace frame[0] id=0 file=scripts/APITests.js line=763"));
    EXPECT_FALSE(game_frame_trace_milestone("sending request #2 evaluate (payload chunk)"));
    EXPECT_FALSE(game_frame_trace_milestone("TCP write requested=128 completed=128"));
}

TEST(DebuggerSession, FrameRedaction) {
    EXPECT_TRUE(check_frame_redaction());
}

TEST(DebuggerSession, TraceRedactsPayload) {
    EXPECT_TRUE(check_trace_redacts_payload());
}

TEST(DebuggerSession, RejectedResponse) {
    EXPECT_TRUE(check_rejected_response());
}

TEST(DebuggerSession, TerminatedEvent) {
    EXPECT_TRUE(check_terminated_event());
}

TEST(DebuggerSession, DisconnectContext) {
    EXPECT_TRUE(check_disconnect_context());
}

TEST(DebuggerSession, TruncatedResponse) {
    EXPECT_TRUE(check_truncated_response());
}

TEST(DebuggerSession, OutgoingPacketBound) {
    EXPECT_TRUE(check_outgoing_packet_bound());
}

TEST(DebuggerSession, EventFrameBound) {
    EXPECT_TRUE(check_event_frame_bound());
}

TEST(DebuggerSession, EventQueueBound) {
    EXPECT_TRUE(check_event_queue_bound());
}

TEST(DebuggerSession, EventBudgetReleased) {
    EXPECT_TRUE(check_event_budget_released());
}

TEST(DebuggerSession, JsonStructureBound) {
    EXPECT_TRUE(check_json_structure_bound());
}

TEST(DebuggerSession, Invalid) {
    EXPECT_TRUE(check_invalid());
}
