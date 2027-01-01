#include "rop_collector.hpp"

#include <gtest/gtest.h>
#include <arpa/inet.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

void put_word(std::array<uint8_t, 40>& packet, size_t offset, uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) packet[offset + i] = static_cast<uint8_t>(value >> (i * 8));
}

std::array<uint8_t, 40> packet(const quickrop::rop::CallStep step,
                                const std::array<uint8_t, 16>& run_id, uint32_t sequence) {
    std::array<uint8_t, 40> bytes{};
    std::memcpy(bytes.data(), "BRP2", 4);
    bytes[4] = 2;
    bytes[5] = step.call == quickrop::rop::Call::CloseFile ? 1 : 0;
    put_word(bytes, 6, static_cast<uint16_t>(step.phase), 2);
    std::copy(run_id.begin(), run_id.end(), bytes.begin() + 8);
    put_word(bytes, 24, static_cast<uint16_t>(step.call), 2);
    put_word(bytes, 26, step.ordinal, 2);
    put_word(bytes, 28, sequence, 4);
    return bytes;
}

bool collect_out_of_order() {
    using namespace quickrop::rop;
    const std::array<CallStep, 7> plan{{
        {Phase::FullZip, Call::DeleteFile, 0},
        {Phase::FullZip, Call::CreateFile, 0},
        {Phase::FullZip, Call::OpenFile, 0},
        {Phase::FullZip, Call::WriteFile, 0},
        {Phase::FullZip, Call::FlushFile, 0},
        {Phase::FullZip, Call::CloseFile, 0},
        {Phase::SaveCommit, Call::Commit, 0},
    }};
    std::array<uint8_t, 16> run_id{};
    run_id.fill(0x4d);
    const int server = socket(AF_INET, SOCK_DGRAM, 0);
    const int client = socket(AF_INET, SOCK_DGRAM, 0);
    if (server < 0 || client < 0) return false;
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = 0;
    if (bind(server, reinterpret_cast<struct sockaddr*>(&local), sizeof(local)) < 0) return false;
    socklen_t local_size = sizeof(local);
    if (getsockname(server, reinterpret_cast<struct sockaddr*>(&local), &local_size) < 0) {
        return false;
    }
    std::thread sender([&]() {
        for (size_t i = plan.size(); i-- > 0;) {
            auto bytes = packet(plan[i], run_id, static_cast<uint32_t>(i + 1));
            if (i == 5) put_word(bytes, 32, 0xdeadbeef, 8);
            sendto(client, bytes.data(), bytes.size(), 0,
                   reinterpret_cast<struct sockaddr*>(&local), sizeof(local));
            if (i == 5) sendto(client, bytes.data(), bytes.size(), 0,
                               reinterpret_cast<struct sockaddr*>(&local), sizeof(local));
        }
    });
    std::vector<uint32_t> observed;
    std::atomic<bool> cancel{false};
    std::string error;
    const bool success = collect_reports(server, local.sin_addr.s_addr, run_id, plan, cancel,
                                         [&](const Report& report) {
                                             observed.push_back(report.sequence);
                                         }, error);
    sender.join();
    close(client);
    close(server);
    if (!success || !error.empty() || observed.size() != plan.size()) return false;
    for (size_t i = 0; i < plan.size(); ++i) {
        if (observed[i] != i + 1) return false;
    }
    return true;
}

bool check_report_story() {
    using namespace quickrop::rop;
    const std::array<std::string, 1> directories{"user0:/quickrop-test"};
    const std::array<PayloadFile, 2> files{{
        {"user0:/quickrop-test/content.zipe", 0, 0},
        {"user0:/quickrop-test/hbui/main.js", 0, 4},
    }};
    ReportStory story(directories, files, 1);
    Report report{};
    const auto describe = [&](Call call, uint16_t ordinal, uint64_t raw) {
        report.call = call;
        report.ordinal = ordinal;
        report.raw_x0 = raw;
        return story.describe(report);
    };
    if (describe(Call::CreateDirectory, 0, 0x402) !=
            "Save directory ready: user0:/quickrop-test (FS::PathAlreadyExists)" ||
        describe(Call::DeleteFile, 0, 0x202) !=
            "No previous file: user0:/quickrop-test/content.zipe (FS::PathNotFound)" ||
        !describe(Call::CreateFile, 0, 0).empty() ||
        describe(Call::OpenFile, 0, 0) !=
            "File created and opened: user0:/quickrop-test/content.zipe (OK)" ||
        !describe(Call::FlushFile, 0, 0).empty() ||
        describe(Call::CloseFile, 0, 0xdeadbeef) !=
            "File flushed and closed: user0:/quickrop-test/content.zipe (flush OK, close void)" ||
        describe(Call::DeleteFile, 1, 0) !=
            "Previous file removed: user0:/quickrop-test/hbui/main.js (OK)" ||
        !describe(Call::CreateFile, 1, 0).empty() ||
        describe(Call::OpenFile, 1, 0) !=
            "File created and opened: user0:/quickrop-test/hbui/main.js (OK)" ||
        describe(Call::WriteFile, 1, 0) !=
            "Payload written: user0:/quickrop-test/hbui/main.js (OK)" ||
        !describe(Call::FlushFile, 0, 0).empty() ||
        describe(Call::CloseFile, 0, 0xdeadbeef) !=
            "File flushed and closed: user0:/quickrop-test/hbui/main.js (flush OK, close void)" ||
        describe(Call::Commit, 0, 0) != "Save committed: user0 (OK)") return false;
    ReportStory chunks(directories, files, 2);
    return chunks.describe(Report{.call = Call::WriteFile, .ordinal = 1}) ==
               "Chunk 1/2 written: user0:/quickrop-test/hbui/main.js (OK)" &&
           chunks.describe(Report{.call = Call::WriteFile, .ordinal = 1}) ==
               "Chunk 2/2 written: user0:/quickrop-test/hbui/main.js (OK)";
}

bool reject_bad_report() {
    using namespace quickrop::rop;
    const CallStep step{Phase::SaveCommit, Call::Commit, 0};
    std::array<uint8_t, 16> run_id{};
    const auto bytes = packet(step, run_id, 1);
    Report report;
    std::string error;
    if (!decode_report(bytes, report, error) || !validate_report(report, step, run_id, 1, error)) {
        return false;
    }
    auto nonzero = bytes;
    put_word(nonzero, 32, 0x402, 8);
    if (!decode_report(nonzero, report, error) ||
        validate_report(report, step, run_id, 1, error)) return false;
    auto bad_flag = bytes;
    bad_flag[5] = 1;
    if (decode_report(bad_flag, report, error)) return false;
    return true;
}

}

TEST(RopReports, CollectOutOfOrder) {
    EXPECT_TRUE(collect_out_of_order());
}

TEST(RopReports, RejectBadReport) {
    EXPECT_TRUE(reject_bad_report());
}

TEST(RopReports, ReportStory) {
    EXPECT_TRUE(check_report_story());
}
