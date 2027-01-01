#include "debugger_socket.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <vector>

namespace {

struct Fd {
    int value;
    ~Fd() { if (value >= 0) close(value); }
};

struct CapturedTransfer {
    bool sending;
    uint64_t offset;
    std::vector<uint8_t> bytes;
};

bool read_full(int fd, uint8_t* output, size_t count) {
    size_t done = 0;
    while (done < count) {
        const ssize_t received = recv(fd, output + done, count - done, 0);
        if (received <= 0) return false;
        done += static_cast<size_t>(received);
    }
    return true;
}

bool serve_one_frame(int fd, size_t expected_expression, bool reply) {
    std::array<uint8_t, 9> header{};
    if (!read_full(fd, header.data(), header.size()) || header.back() != '\n') return false;
    size_t length = 0;
    for (size_t index = 0; index < 8; ++index) {
        const uint8_t byte = header[index];
        if ((byte < '0' || byte > '9') && (byte < 'a' || byte > 'f')) return false;
        length = length * 16 + (byte <= '9' ? byte - '0' : byte - 'a' + 10);
    }
    if (length == 0 || length > (1 << 20)) return false;
    std::vector<uint8_t> body(length);
    if (!read_full(fd, body.data(), body.size()) || body.back() != '\n') return false;
    bool parsed = false;
    const quickrop::Json object = quickrop::parse_json(
        std::string_view(reinterpret_cast<const char*>(body.data()), length - 1), parsed);
    if (!parsed) return false;
    const quickrop::JsonRef request = quickrop::json_field(object, "request");
    const quickrop::JsonRef args = quickrop::json_field(request, "args");
    const quickrop::JsonRef expression = quickrop::json_field(args, "expression");
    const bool valid = expression && expression->get().is_string() &&
        expression->get().get_ref<const std::string&>().size() == expected_expression;
    if (!valid || !reply) return valid;
    constexpr char response[] =
        "{\"type\":\"response\",\"request_seq\":1,\"body\":{\"result\":\"42\"}}";
    char reply_header[10]{};
    std::snprintf(reply_header, sizeof(reply_header), "%08zx\n", sizeof(response));
    for (char byte : std::string(reply_header, 9) + response + "\n") {
        if (send(fd, &byte, 1, 0) != 1) return false;
    }
    return true;
}

bool roundtrip(bool reply, bool blocking) {
    int sockets[2]{};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) return false;
    Fd client{sockets[0]};
    Fd server{sockets[1]};
    const int flags = fcntl(client.value, F_GETFL);
    if (flags < 0) return false;
    const int wanted = blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK;
    if (fcntl(client.value, F_SETFL, wanted) != 0) return false;
    const int observed = fcntl(client.value, F_GETFL);
    if (observed < 0 || ((observed & O_NONBLOCK) == 0) != blocking) return false;
    if (blocking) {
        timeval timeout{};
        timeout.tv_usec = 250'000;
        if (setsockopt(client.value, SOL_SOCKET, SO_RCVTIMEO,
                       &timeout, sizeof(timeout)) < 0 ||
            setsockopt(client.value, SOL_SOCKET, SO_SNDTIMEO,
                       &timeout, sizeof(timeout)) < 0) return false;
    }
    const int buffer_bytes = 1024;
    if (setsockopt(client.value, SOL_SOCKET, SO_SNDBUF,
                   &buffer_bytes, sizeof(buffer_bytes)) != 0) return false;
    std::atomic<bool> cancel{false};
    std::vector<std::string> events;
    std::vector<CapturedTransfer> wire;
    quickrop::debugger::SocketTransport transport({
        client.value, cancel,
        [&](const std::string& line) { events.push_back(line); },
        [&](bool sending, uint64_t offset, std::span<const uint8_t> bytes) {
            wire.push_back({sending, offset, {bytes.begin(), bytes.end()}});
        },
    });
    bool server_ok = false;
    std::thread peer([&] {
        server_ok = serve_one_frame(server.value, 900, reply);
        if (!reply) shutdown(server.value, SHUT_RDWR);
    });
    quickrop::debugger::Session session(transport);
    std::string result;
    std::string error;
    const bool success = session.evaluate(std::string(900, 'A'), result, error);
    peer.join();
    if (!server_ok || success != reply) return false;
    if (reply && result != "42") return false;
    if (!reply && error.find("while waiting for response #1 to evaluate") ==
                      std::string::npos) return false;
    bool saw_read = false;
    bool saw_write = false;
    bool saw_duplicate = false;
    for (const auto& event : events) {
        saw_read |= event.find("TCP read requested=") != std::string::npos;
        saw_write |= event.find("TCP write requested=") != std::string::npos;
        saw_duplicate |= event.find("TCP send requested=") != std::string::npos;
    }
    bool captured_send = false;
    bool captured_recv = false;
    bool captured_payload = false;
    constexpr std::array<uint8_t, 4> marker{'A', 'A', 'A', 'A'};
    for (const auto& item : wire) {
        captured_send |= item.sending && item.offset == 0;
        captured_recv |= !item.sending && item.offset == 0;
        captured_payload |= item.sending &&
            std::search(item.bytes.begin(), item.bytes.end(), marker.begin(), marker.end()) !=
                item.bytes.end();
    }
    for (const auto& event : events) {
        if (event.find("AAAAAAAA") != std::string::npos) return false;
    }
    return saw_read && saw_write && !saw_duplicate && captured_send &&
           (!reply || captured_recv) && captured_payload;
}

bool cancels_idle_read() {
    int sockets[2]{};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) return false;
    Fd client{sockets[0]};
    Fd server{sockets[1]};
    std::atomic<bool> cancel{false};
    quickrop::debugger::SocketTransport transport({
        client.value, cancel, {}, {},
    });
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        cancel.store(true);
    });
    std::array<uint8_t, 9> header{};
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    const bool received = transport.read_exact(header, error);
    stopper.join();
    return !received && error.find("stopped") != std::string::npos &&
        std::chrono::steady_clock::now() - start < std::chrono::seconds(1);
}

bool rejects_invalid_socket() {
    std::atomic<bool> cancel{false};
    quickrop::debugger::SocketTransport transport({
        -1, cancel, {}, {},
    });
    quickrop::debugger::Session session(transport);
    std::string result;
    std::string error;
    return !session.evaluate("41+1", result, error) &&
           error.find("not configured") != std::string::npos;
}

}

TEST(DebuggerSocket, ReplyOnNonblockingSocket) {
    EXPECT_TRUE(roundtrip(true, false));
}

TEST(DebuggerSocket, PeerCloseOnNonblockingSocket) {
    EXPECT_TRUE(roundtrip(false, false));
}

TEST(DebuggerSocket, ReplyOnBlockingSocket) {
    EXPECT_TRUE(roundtrip(true, true));
}

TEST(DebuggerSocket, PeerCloseOnBlockingSocket) {
    EXPECT_TRUE(roundtrip(false, true));
}

TEST(DebuggerSocket, CancelsIdleRead) {
    EXPECT_TRUE(cancels_idle_read());
}

TEST(DebuggerSocket, RejectsInvalidSocket) {
    EXPECT_TRUE(rejects_invalid_socket());
}

TEST(DebuggerSocket, CloseWatchRequiresAnObservedPeerClose) {
    int sockets[2]{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    Fd client{sockets[0]};
    Fd server{sockets[1]};
    std::atomic<bool> cancel{false};
    EXPECT_FALSE(quickrop::debugger::wait_closed(
        client.value, cancel, std::chrono::milliseconds(25)));
    const uint8_t byte = 0x42;
    ASSERT_EQ(send(server.value, &byte, 1, 0), 1);
    EXPECT_FALSE(quickrop::debugger::wait_closed(
        client.value, cancel, std::chrono::milliseconds(25)));
    uint8_t observed = 0;
    ASSERT_EQ(recv(client.value, &observed, 1, MSG_PEEK), 1);
    EXPECT_EQ(observed, byte);
    ASSERT_EQ(recv(client.value, &observed, 1, 0), 1);
    ASSERT_EQ(shutdown(server.value, SHUT_WR), 0);
    EXPECT_TRUE(quickrop::debugger::wait_closed(
        client.value, cancel, std::chrono::milliseconds(200)));
}

TEST(DebuggerSocket, CloseWatchDoesNotTreatInvalidSocketOrStopAsPeerClose) {
    int sockets[2]{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    Fd client{sockets[0]};
    Fd server{sockets[1]};
    std::atomic<bool> cancel{true};
    EXPECT_FALSE(quickrop::debugger::wait_closed(
        client.value, cancel, std::chrono::milliseconds(100)));
    cancel.store(false);
    ASSERT_EQ(close(client.value), 0);
    client.value = -1;
    EXPECT_FALSE(quickrop::debugger::wait_closed(
        client.value, cancel, std::chrono::milliseconds(100)));
}

TEST(DebuggerSocket, ProtocolBindsSessionToBorrowedSocket) {
    static_assert(!std::is_copy_constructible_v<quickrop::debugger::MinecraftProtocol>);
    static_assert(!std::is_move_constructible_v<quickrop::debugger::MinecraftProtocol>);
    int sockets[2]{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    Fd client{sockets[0]};
    Fd server{sockets[1]};
    std::atomic<bool> cancel{false};
    quickrop::debugger::MinecraftProtocol protocol({
        client.value, cancel, {}, {},
    });
    bool server_ok = false;
    std::thread peer([&] { server_ok = serve_one_frame(server.value, 3, true); });
    std::string result;
    std::string error;
    const bool evaluated = protocol.session().evaluate("1+1", result, error);
    peer.join();
    EXPECT_TRUE(server_ok);
    EXPECT_TRUE(evaluated) << error;
    EXPECT_EQ(result, "42");
    EXPECT_GE(fcntl(client.value, F_GETFD), 0);
}
