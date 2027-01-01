#include "debugger_session.hpp"
#include "exploit_chain.hpp"
#include "exploit_entry.hpp"
#include "exploit_staging.hpp"
#include "rop_image.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return {std::istreambuf_iterator<char>{file}, {}};
}

class FakeDebugger final : public quickrop::debugger::Transport {
public:
    explicit FakeDebugger(std::vector<uint8_t> input) : incoming(std::move(input)) {}

    bool read_exact(std::span<uint8_t> bytes, std::string& error) override {
        if (bytes.size() > incoming.size() - offset) {
            error = "Fake debugger reached end of responses.";
            return false;
        }
        std::copy_n(incoming.data() + offset, bytes.size(), bytes.data());
        offset += bytes.size();
        return true;
    }

    bool write_all(std::span<const uint8_t> bytes, std::string&) override {
        outgoing.insert(outgoing.end(), bytes.begin(), bytes.end());
        ++write_calls;
        return true;
    }

    std::vector<uint8_t> incoming;
    std::vector<uint8_t> outgoing;
    size_t offset = 0;
    size_t write_calls = 0;
};

size_t count_frames(const std::vector<uint8_t>& wire) {
    size_t position = 0;
    size_t count = 0;
    while (position < wire.size()) {
        if (wire.size() - position < 10 || wire[position + 8] != '\n') return 0;
        size_t size = 0;
        for (size_t digit = 0; digit < 8; ++digit) {
            const uint8_t ch = wire[position + digit];
            if ((ch < '0' || ch > '9') && (ch < 'a' || ch > 'f')) return 0;
            size = size * 16 + (ch <= '9' ? ch - '0' : ch - 'a' + 10);
        }
        position += 9 + size;
        if (position > wire.size() || wire[position - 1] != '\n') return 0;
        ++count;
    }
    return count;
}

std::vector<uint8_t> without_arithmetic_control(const std::vector<uint8_t>& wire,
                                                bool outgoing) {
    if (count_frames(wire) == 0) return {};
    std::vector<uint8_t> result;
    for (size_t position = 0; position < wire.size();) {
        const size_t size = std::stoul(std::string(wire.begin() + position,
                                                   wire.begin() + position + 8), nullptr, 16);
        const size_t end = position + 9 + size;
        bool parsed = false;
        quickrop::debugger::Json message = quickrop::parse_json(
            std::string_view(reinterpret_cast<const char*>(wire.data() + position + 9),
                             size - 1), parsed);
        if (!parsed || !message.is_object()) return {};
        quickrop::debugger::Json& request =
            outgoing && message.contains("request") && message["request"].is_object() ?
            message["request"] : message;
        const auto sequence = quickrop::json_field(request, "request_seq");
        std::int64_t sequence_value = 0;
        if (quickrop::json_integer(sequence, sequence_value) && sequence_value == 2) {
            position = end;
            continue;
        }
        if (!quickrop::json_integer(sequence, sequence_value) || sequence_value < 3) {
            result.insert(result.end(), wire.begin() + position, wire.begin() + end);
            position = end;
            continue;
        }
        request["request_seq"] = sequence_value - 1;
        const std::string body = quickrop::dump_compact(message);
        const size_t body_size = body.size();
        if (body_size >= 1 << 20) return {};
        constexpr char hex[] = "0123456789abcdef";
        std::array<char, 9> header{};
        uint32_t length = static_cast<uint32_t>(body_size + 1);
        for (size_t digit = 0; digit < 8; ++digit) {
            header[7 - digit] = hex[length & 15];
            length >>= 4;
        }
        header[8] = '\n';
        result.insert(result.end(), header.begin(), header.end());
        result.insert(result.end(), body.begin(), body.end());
        result.push_back('\n');
        position = end;
    }
    return result;
}

std::pair<unsigned, size_t> request_frame(const std::vector<uint8_t>& wire,
                                          std::string_view expression_prefix) {
    size_t position = 0;
    size_t frame = 0;
    while (position + 9 < wire.size()) {
        const size_t size = std::stoul(std::string(wire.begin() + position,
                                                   wire.begin() + position + 8), nullptr, 16);
        if (position + 9 + size > wire.size()) break;
        ++frame;
        bool parsed = false;
        const quickrop::debugger::Json message = quickrop::parse_json(
            std::string_view(reinterpret_cast<const char*>(wire.data() + position + 9),
                             size - 1), parsed);
        const quickrop::JsonRef request =
            parsed ? quickrop::json_field(message, "request") : quickrop::JsonRef{};
        const auto args = quickrop::json_field(request, "args");
        const auto expression = quickrop::json_field(args, "expression");
        const auto sequence = quickrop::json_field(request, "request_seq");
        std::int64_t sequence_value = 0;
        if (expression && expression->get().is_string() &&
            expression->get().get_ref<const std::string&>().starts_with(expression_prefix) &&
            quickrop::json_integer(sequence, sequence_value)) {
            return {static_cast<unsigned>(sequence_value), frame};
        }
        position += 9 + size;
    }
    return {};
}

size_t response_offset(const std::vector<uint8_t>& wire, unsigned sequence) {
    size_t position = 0;
    while (position + 9 < wire.size()) {
        const size_t size = std::stoul(std::string(wire.begin() + position,
                                                   wire.begin() + position + 8), nullptr, 16);
        if (position + 9 + size > wire.size()) return wire.size();
        const std::string body(wire.begin() + position + 9,
                               wire.begin() + position + 9 + size - 1);
        if (body.find("\"request_seq\":" + std::to_string(sequence)) !=
            std::string::npos) return position;
        position += 9 + size;
    }
    return wire.size();
}

bool verify_wire(const FakeDebugger& transport, const std::vector<uint8_t>& expected,
                 size_t expected_frames, bool complete) {
    const size_t frames = count_frames(transport.outgoing);
    const bool same_wire = transport.outgoing.size() <= expected.size() &&
        std::equal(transport.outgoing.begin(), transport.outgoing.end(), expected.begin());
    if (same_wire && transport.write_calls == frames && frames == expected_frames &&
        (!complete || transport.outgoing == expected)) return true;
    const size_t mismatch = std::mismatch(transport.outgoing.begin(), transport.outgoing.end(),
                                          expected.begin(), expected.end()).first -
                            transport.outgoing.begin();
    std::cerr << "Debugger wire differs at byte " << mismatch << ", C++ bytes="
              << transport.outgoing.size() << ", fixture bytes=" << expected.size()
              << ", writes=" << transport.write_calls << ", frames=" << frames << '\n';
    return false;
}

enum class CloseAt { None, Script, FirstChunk };

bool check_case(CloseAt close_at, bool reject_script = false) {
    using namespace quickrop;
    const bool close_early = close_at != CloseAt::None;
    const bool script_close = close_at == CloseAt::Script;
    auto incoming = without_arithmetic_control(
        read_file("tests/fixtures/debugger-incoming.bin"), false);
    const auto expected = without_arithmetic_control(
        read_file("tests/fixtures/debugger-outgoing.bin"), true);
    const auto script = read_file("build/romfs/quickjs/bundle.js");
    if (incoming.empty() || expected.empty() || script.empty()) return false;
    const auto script_frame = request_frame(expected, "(new Function(globalThis.__GSRC");
    const auto payload_frame = request_frame(expected, "__BEDROP_GUEST.writeBase64Chunk(");
    if (script_frame.first == 0 || payload_frame.first == 0) return false;
    const auto closing = script_close ? script_frame : payload_frame;
    if (close_early) {
        const size_t end = response_offset(incoming, closing.first);
        if (end == incoming.size()) return false;
        incoming.resize(end);
        if (reject_script) {
            const std::string response = "{\"type\":\"response\",\"request_seq\":" +
                std::to_string(closing.first) +
                ",\"success\":false,\"error\":{\"code\":41,\"message\":\"invalid QuickJS script\"}}";
            char header[10]{};
            std::snprintf(header, sizeof(header), "%08x\n",
                          static_cast<uint32_t>(response.size() + 1));
            incoming.insert(incoming.end(), header, header + 9);
            incoming.insert(incoming.end(), response.begin(), response.end());
            incoming.push_back('\n');
        }
    }
    FakeDebugger transport(std::move(incoming));
    debugger::Session session(transport);
    std::string error;
    uint64_t pending = 0;
    if (!entry::queue_pending_frame(session, pending, error) ||
        !entry::await_game_test_frame(session, pending, {}, error)) {
        std::cerr << error << '\n';
        return false;
    }
    const bool installed = staging::install_quickjs_script(session,
        std::string(script.begin(), script.end()), error);
    if (script_close) {
        const bool attributed = reject_script
            ? error.find("code=41 message=invalid QuickJS script") != std::string::npos
            : error.find("while waiting for response #" + std::to_string(closing.first) +
                         " to evaluate") != std::string::npos;
        return !installed && attributed && transport.offset == transport.incoming.size() &&
               verify_wire(transport, expected, closing.second, false);
    }
    if (!installed) {
        std::cerr << error << '\n';
        return false;
    }
    std::array<uint8_t, rop::SCRATCH_SIZE> scratch{};
    if (!rop::scratch_template("user0:/games/com.mojang/resource_packs/payload/manifest.json",
                               scratch, error)) return false;
    std::atomic<bool> cancel{false};
    if (!staging::stage_latin1(session, "__TELSTR", scratch, cancel, error)) {
        std::cerr << error << '\n';
        return false;
    }
    std::vector<uint8_t> payload(307576);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = (i * 13 + 7) & 255;
    const bool staged = staging::stage_payload(session, payload, cancel, {}, error);
    if (staged == close_early || transport.offset != transport.incoming.size()) {
        std::cerr << "Fake debugger staging result differs: " << error << '\n';
        return false;
    }
    if (close_early && error.find("while waiting for response #" +
                                  std::to_string(closing.first) + " to evaluate") ==
                           std::string::npos) {
        std::cerr << "Premature close was not attributed to the first payload chunk.\n";
        return false;
    }
    if (!close_early && !exploit::fire(session, error)) {
        std::cerr << error << '\n';
        return false;
    }
    return verify_wire(transport, expected,
                       close_early ? closing.second : count_frames(expected), !close_early);
}

}

TEST(DebuggerWire, Complete) {
    EXPECT_TRUE(check_case(CloseAt::None));
}

TEST(DebuggerWire, ScriptCloses) {
    EXPECT_TRUE(check_case(CloseAt::Script));
}

TEST(DebuggerWire, ScriptRejects) {
    EXPECT_TRUE(check_case(CloseAt::Script, true));
}

TEST(DebuggerWire, FirstChunkCloses) {
    EXPECT_TRUE(check_case(CloseAt::FirstChunk));
}
