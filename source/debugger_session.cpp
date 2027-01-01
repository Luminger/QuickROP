#include "debugger_session.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

namespace quickrop::debugger {
namespace {

constexpr size_t kMaxFrame = 1 << 20;
constexpr size_t kMaxEvents = 4096;
constexpr size_t kMaxBufferedFrameBytes = 64 * 1024;
constexpr size_t kMaxBufferedBytes = 2 * 1024 * 1024;
constexpr size_t kMaxJsonStructureTokens = 8192;
constexpr size_t kMaxJsonDepth = 128;

bool bounded_json_structure(std::span<const uint8_t> bytes) {
    size_t tokens = 0;
    size_t depth = 0;
    bool quoted = false;
    bool escaped = false;
    for (uint8_t byte : bytes) {
        if (quoted) {
            if (escaped) {
                escaped = false;
            } else if (byte == '\\') {
                escaped = true;
            } else if (byte == '"') {
                quoted = false;
            }
            continue;
        }
        if (byte == '"') {
            quoted = true;
        } else if (byte == '{' || byte == '[') {
            if (++depth > kMaxJsonDepth || ++tokens > kMaxJsonStructureTokens) return false;
        } else if (byte == '}' || byte == ']') {
            if (depth == 0) return false;
            --depth;
        } else if ((byte == ',' || byte == ':') && ++tokens > kMaxJsonStructureTokens) {
            return false;
        }
    }
    return !quoted && depth == 0;
}

std::string expression_kind(const Json& args) {
    const JsonRef value = json_field(args, "expression");
    if (!value || !value->get().is_string()) return "unknown expression";
    const std::string& expression = value->get().get_ref<const std::string&>();
    if (expression == "41+1") return "paused-frame control";
    if (expression.starts_with("test.getDimension().runCommand('gametest run ")) {
        if (expression.find("create_explosion_basic") != std::string::npos) {
            return "GameTest create_explosion_basic";
        }
        if (expression.find("explosion_event") != std::string::npos) {
            return "GameTest explosion_event";
        }
        return "GameTest command";
    }
    if (expression.starts_with("globalThis._G")) return "QuickJS script source";
    if (expression.starts_with("(new Function(globalThis.__GSRC")) return "QuickJS script install";
    if (expression.starts_with("__BEDROP_GUEST.writeBase64Chunk(")) return "payload chunk";
    if (expression.starts_with("globalThis.__TELSTR") ||
        expression.starts_with("globalThis._L__TELSTR")) return "scratch staging";
    if (expression.starts_with("globalThis.__CHAINSTR") ||
        expression.starts_with("globalThis._L__CHAINSTR")) return "ROP staging";
    if (expression.find("globalThis.__F=new Function(__SOURCE)") != std::string::npos) {
        return "GameTest local compilation";
    }
    if (expression == "__PATHSTR.replace(/^./,function(ch,i){return __F()}).length") {
        return "native chain fire";
    }
    if (expression.find("replace(/./g,function(ch,i){") != std::string::npos) {
        return "native pointer leak";
    }
    return "paused evaluation";
}

bool event_of(const Json& value, std::string_view name) {
    const JsonRef type = json_field(value, "type");
    const JsonRef event = json_field(json_field(value, "event"), "type");
    return json_string_equals(type, "event") && json_string_equals(event, name);
}

bool stopped(const Json& value) {
    return event_of(value, "StoppedEvent");
}

bool terminated(const Json& value) {
    return event_of(value, "terminated");
}

std::string frame_summary(const Json& frame, size_t index) {
    const JsonRef id = json_field(frame, "id");
    const JsonRef line = json_field(frame, "line");
    const JsonRef filename = json_field(frame, "filename");
    std::string path = "[redacted path]";
    if (filename && filename->get().is_string()) {
        const std::string& text = filename->get().get_ref<const std::string&>();
        if (text.starts_with("scripts/") && text.size() <= 96 &&
            std::all_of(text.begin(), text.end(), [](unsigned char ch) {
                return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                       (ch >= '0' && ch <= '9') || ch == '/' || ch == '.' ||
                       ch == '_' || ch == '-';
            })) path = text;
    }
    std::int64_t id_value = 0;
    std::int64_t line_value = 0;
    return "stackTrace frame[" + std::to_string(index) + "] id=" +
           (json_integer(id, id_value) ? std::to_string(id_value) : "[missing]") +
           " file=" + path + " line=" +
           (json_integer(line, line_value) ? std::to_string(line_value) : "[missing]");
}

std::string rejection_detail(const Json& response) {
    const JsonRef rejected = json_field(response, "error");
    const JsonRef code = json_field(rejected, "code");
    const JsonRef message = rejected && rejected->get().is_string() ? rejected :
        json_field(rejected, "message");
    std::string detail;
    std::int64_t code_value = 0;
    if (json_integer(code, code_value)) detail = " code=" + std::to_string(code_value);
    if (message && message->get().is_string()) {
        const std::string& text = message->get().get_ref<const std::string&>();
        const bool printable = !text.empty() && text.size() <= 160 &&
            std::all_of(text.begin(), text.end(), [](unsigned char ch) {
                return ch >= 0x20 && ch < 0x7f;
            });
        if (printable && text.find("globalThis") == std::string::npos &&
            text.find("__BEDROP") == std::string::npos &&
            text.find("writeBase64Chunk") == std::string::npos) {
            detail += " message=" + text;
        } else {
            detail += " message=[redacted]";
        }
    }
    return detail;
}
}

void Session::trace(const std::string& message) const {
    if (trace_) trace_(message);
}

bool Session::buffer_event(Json value, std::string& error) {
    if (events_.size() >= kMaxEvents || last_frame_bytes_ > kMaxBufferedFrameBytes ||
        last_frame_bytes_ > kMaxBufferedBytes - buffered_bytes_) {
        error = "Debugger unsolicited events exceeded the byte or count limit.";
        return false;
    }
    buffered_bytes_ += last_frame_bytes_;
    events_.push_back({std::move(value), last_frame_bytes_});
    return true;
}

bool Session::send(const Json& value, std::string& error) {
    if (!value.is_object()) {
        error = "Debugger request is not a JSON object.";
        return false;
    }
    const std::string encoded = dump_compact(value);
    const size_t size = encoded.size();
    if (size + 10 > kMaxOutgoingFrame) {
        error = "Debugger frame of " + std::to_string(size + 10) + " bytes exceeds the " +
            std::to_string(kMaxOutgoingFrame) + "-byte packet bound.";
        return false;
    }
    std::array<char, 10> header{};
    if (std::snprintf(header.data(), header.size(), "%08zx\n", size + 1) != 9) {
        error = "Debugger frame length is invalid.";
        return false;
    }
    std::vector<uint8_t> frame;
    frame.reserve(9 + size + 1);
    frame.insert(frame.end(), header.begin(), header.begin() + 9);
    const auto* payload = reinterpret_cast<const uint8_t*>(encoded.data());
    frame.insert(frame.end(), payload, payload + size);
    frame.push_back('\n');
    return transport_.write_all(frame, error);
}
Json Session::receive(std::string& error) {
    std::array<uint8_t, 9> header{};
    if (!transport_.read_exact(header, error)) {
        error += " while waiting for " +
            (waiting_for_.empty() ? std::string("debugger data") : waiting_for_) + ".";
        return {};
    }
    if (header[8] != '\n') {
        error = "Debugger frame has no header terminator.";
        return {};
    }
    size_t size = 0;
    for (size_t i = 0; i < 8; ++i) {
        const uint8_t byte = header[i];
        const int digit = byte >= '0' && byte <= '9' ? byte - '0' :
                          byte >= 'a' && byte <= 'f' ? byte - 'a' + 10 :
                          byte >= 'A' && byte <= 'F' ? byte - 'A' + 10 : -1;
        if (digit < 0) {
            error = "Debugger frame has an invalid hex length.";
            return {};
        }
        size = size * 16 + static_cast<size_t>(digit);
    }
    if (size == 0 || size > kMaxFrame) {
        error = "Debugger frame length exceeds the protocol limit.";
        return {};
    }
    std::vector<uint8_t> bytes(size);
    if (!transport_.read_exact(bytes, error)) {
        error += " while reading " +
            (waiting_for_.empty() ? std::string("debugger data") : waiting_for_) + ".";
        return {};
    }
    if (bytes.back() != '\n') {
        error = "Debugger frame has no body terminator.";
        return {};
    }
    if (!bounded_json_structure({bytes.data(), size - 1})) {
        error = "Debugger JSON is too deep or has too many elements.";
        return {};
    }
    bool parsed = false;
    Json value = parse_json(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), size - 1), parsed);
    if (!parsed || !value.is_object()) {
        error = "Debugger frame does not contain a JSON object.";
        return {};
    }
    last_frame_bytes_ = size;
    return value;
}

uint64_t Session::begin_request(std::string_view command, const Json& args, std::string& error) {
    if (command.empty() || !args.is_object() ||
        sequence_ >= static_cast<uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        error = "Debugger request has an invalid command, arguments, or sequence.";
        return 0;
    }
    const uint64_t sequence = sequence_ + 1;
    const JsonRef expression = json_field(args, "expression");
    const std::string detail = command == "evaluate"
        ? " (" + expression_kind(args) + ", " +
              std::to_string(expression && expression->get().is_string() ?
                  expression->get().get_ref<const std::string&>().size() : 0) + " bytes)"
        : std::string{};
    Json request = Json::object();
    request["command"] = std::string(command);
    request["request_seq"] = static_cast<std::int64_t>(sequence);
    request["args"] = args;
    Json envelope = Json::object();
    envelope["version"] = 1;
    envelope["type"] = "request";
    envelope["request"] = request;
    const std::string summary = "request #" + std::to_string(sequence) + " " +
                                std::string(command) + detail;
    trace("sending " + summary);
    if (!send(envelope, error)) {
        trace("send failed " + summary + ": " + error);
        return 0;
    }
    sequence_ = sequence;
    last_command_ = command;
    trace("sent " + summary);
    return sequence;
}
Json Session::await_response(uint64_t sequence, std::string& error) {
    if (sequence == 0) {
        error = "Cannot wait for a zero debugger sequence.";
        return {};
    }
    waiting_for_ = "response #" + std::to_string(sequence) + " to " + last_command_;
    for (;;) {
        Json value = receive(error);
        if (!value.is_object()) return {};
        const JsonRef type = json_field(value, "type");
        const JsonRef request_sequence = json_field(value, "request_seq");
        std::int64_t request_id = 0;
        if (json_string_equals(type, "response") &&
            json_integer(request_sequence, request_id) && request_id >= 0 &&
            static_cast<uint64_t>(request_id) == sequence) {
            const JsonRef success = json_field(value, "success");
            const JsonRef rejection = json_field(value, "error");
            if ((success && success->get().is_boolean() && !success->get().get<bool>()) ||
                (rejection && !rejection->get().is_null())) {
                error = "Minecraft rejected " + waiting_for_ +
                    rejection_detail(value) + ".";
                return {};
            }
            trace("received " + waiting_for_);
            if (last_command_ == "stackTrace") {
                const JsonRef frames = json_field(value, "body");
                if (frames && frames->get().is_array()) {
                    const size_t count = frames->get().size();
                    trace("stackTrace frame count=" + std::to_string(count));
                    for (size_t i = 0; i < std::min<size_t>(count, 8); ++i) {
                        trace(frame_summary(frames->get()[i], i));
                    }
                }
            }
            waiting_for_.clear();
            return value;
        }
        if (terminated(value)) {
            error = "Minecraft ended the debug session (terminated event) while awaiting " +
                    waiting_for_ + ".";
            return {};
        }
        if (stopped(value)) trace("received StoppedEvent while awaiting response");
        if (!buffer_event(std::move(value), error)) return {};
    }
}
Json Session::request(std::string_view command, const Json& args, std::string& error) {
    const uint64_t sequence = begin_request(command, args, error);
    return sequence ? await_response(sequence, error) : Json{};
}
Json Session::wait_stopped(std::string& error) {
    waiting_for_ = "StoppedEvent after " + last_command_;
    for (auto it = events_.begin(); it != events_.end(); ++it) {
        if (stopped(it->value)) {
            Json value = std::move(it->value);
            buffered_bytes_ -= it->frame_bytes;
            events_.erase(it);
            trace("used buffered " + waiting_for_);
            waiting_for_.clear();
            return value;
        }
    }
    for (;;) {
        Json value = receive(error);
        if (!value.is_object()) return {};
        if (stopped(value)) {
            trace("received " + waiting_for_);
            waiting_for_.clear();
            return value;
        }
        if (terminated(value)) {
            error = "Minecraft ended the debug session (terminated event) while awaiting " +
                    waiting_for_ + ".";
            return {};
        }
        if (!buffer_event(std::move(value), error)) return {};
    }
}

Json Session::frames(std::string& error) {
    Json args = Json::object();
    Json response = request("stackTrace", args, error);
    if (!response.is_object()) return {};
    const JsonRef body = json_field(response, "body");
    if (!body || !body->get().is_array()) {
        error = "Debugger stackTrace did not return frame list.";
        return {};
    }
    return body->get();
}
bool Session::legacy_breakpoints(std::string_view path, std::span<const uint32_t> lines,
                                 std::string& error) {
    if (path.empty() || lines.empty()) {
        error = "Debugger breakpoint location is invalid.";
        return false;
    }
    Json breakpoints = Json::array();
    for (uint32_t line : lines) {
        if (line == 0) {
            error = "Debugger breakpoint line is zero.";
            return false;
        }
        breakpoints.push_back(Json{{"line", static_cast<std::int64_t>(line)}});
    }
    Json definition = Json{
        {"path", std::string(path)},
        {"breakpoints", breakpoints},
    };
    Json message = Json{
        {"version", 1},
        {"type", "breakpoints"},
        {"breakpoints", definition},
    };
    last_command_ = "breakpoints";
    const bool sent = send(message, error);
    if (sent) trace("set breakpoints on scripts/APITests.js");
    return sent;
}
bool Session::evaluate(const std::string& expression, std::string& result, std::string& error) {
    if (expression.empty()) {
        error = "Debugger evaluate expression is empty.";
        return false;
    }
    Json args = Json{
        {"frameId", 0},
        {"expression", expression},
    };
    Json response = request("evaluate", args, error);
    if (!response.is_object()) return false;
    const JsonRef value = json_field(json_field(response, "body"), "result");
    if (!value || value->get().is_object() || value->get().is_array()) {
        error = "Debugger evaluate response has no scalar result.";
        return false;
    }
    if (value->get().is_string()) {
        result = value->get().get_ref<const std::string&>();
        return true;
    }
    result = dump_compact(value->get());
    return true;
}
}
