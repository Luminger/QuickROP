#include "checklist.hpp"
#include "lcs_policy.hpp"
#include "ldn_mitm.hpp"
#include "ldn_state.hpp"
#include "peer_summary.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

using quickrop::exploit::LdnMachine;
using quickrop::exploit::LdnStage;

bool happy_path() {
    LdnMachine machine;
    std::string error;
    for (LdnStage next : {LdnStage::Initialized, LdnStage::StationOpen, LdnStage::Ready,
                          LdnStage::HostFound, LdnStage::Associated, LdnStage::Lost,
                          LdnStage::Closed}) {
        if (!machine.advance(next, error)) return false;
    }
    return machine.is(LdnStage::Closed);
}

bool rejects_skips() {
    LdnMachine machine;
    std::string error;
    if (machine.advance(LdnStage::Associated, error) || error.empty()) return false;
    if (error.find("idle -> associated") == std::string::npos) return false;
    if (!machine.advance(LdnStage::Initialized, error) ||
        !machine.advance(LdnStage::StationOpen, error) ||
        !machine.advance(LdnStage::Ready, error)) return false;
    return !machine.advance(LdnStage::Associated, error);
}

bool closed_is_terminal() {
    LdnMachine machine;
    std::string error;
    if (!machine.advance(LdnStage::Closed, error)) return false;
    return !machine.advance(LdnStage::Initialized, error);
}

bool association_can_be_lost() {
    LdnMachine machine;
    std::string error;
    if (!machine.advance(LdnStage::Initialized, error) ||
        !machine.advance(LdnStage::StationOpen, error) ||
        !machine.advance(LdnStage::Ready, error) ||
        !machine.advance(LdnStage::HostFound, error) ||
        !machine.advance(LdnStage::Associated, error) ||
        !machine.advance(LdnStage::Lost, error)) return false;
    return !machine.advance(LdnStage::Associated, error);
}

bool refuses_system_update_requests() {
    using quickrop::delivery::LcsAction;
    using quickrop::delivery::lcs_action;
    for (unsigned kind = 0; kind <= 255; ++kind) {
        const bool system_request = kind == 12 || kind == 14 || kind == 16;
        if ((lcs_action(static_cast<std::uint8_t>(kind)) ==
             LcsAction::RefuseSystemUpdate) != system_request) return false;
    }
    for (std::uint32_t receiver_version : {0U, 1U, std::numeric_limits<std::uint32_t>::max()}) {
        if (quickrop::delivery::kAdvertisedSystemVersion > receiver_version) return false;
    }
    return true;
}

bool preserves_application_requests() {
    using quickrop::delivery::LcsAction;
    using quickrop::delivery::lcs_action;
    return lcs_action(7) == LcsAction::Join && lcs_action(8) == LcsAction::Reject &&
           lcs_action(10) == LcsAction::Start && lcs_action(11) == LcsAction::Reject &&
           lcs_action(18) == LcsAction::PrepareApplication &&
           lcs_action(20) == LcsAction::SendApplication &&
           lcs_action(28) == LcsAction::Complete && lcs_action(9) == LcsAction::Ignore;
}

}

TEST(LdnState, LabelsAreStringViews) {
    static_assert(std::is_same_v<decltype(quickrop::exploit::LdnPolicy::name(LdnStage::Idle)),
                                 std::string_view>);
}

TEST(LdnState, HappyPath) {
    EXPECT_TRUE(happy_path());
}

TEST(LdnState, GameServiceRequiresNoMitm) {
    using quickrop::NativeLdnRoute;
    EXPECT_FALSE(quickrop::native_ldn_mitm_blocks(NativeLdnRoute::System, true));
    EXPECT_FALSE(quickrop::native_ldn_mitm_blocks(NativeLdnRoute::Game, false));
    EXPECT_TRUE(quickrop::native_ldn_mitm_blocks(NativeLdnRoute::Game, true));
    quickrop::PrereqItem item;
    quickrop::apply_scan_update(item, {quickrop::ScanState::Failed,
                                       std::string(quickrop::kLdnMitmMustDisable)});
    EXPECT_FALSE(item.ok);
    EXPECT_FALSE(item.pending);
    EXPECT_TRUE(item.status_is_error);
    EXPECT_EQ(item.status, "ldn_mitm must not be present; disable it and reboot");
}

TEST(LdnState, SystemCheckPassesAfterSigning) {
    quickrop::PrereqResult prereqs;
    prereqs.items = {{"System check", "Firmware signing material", false, true,
                      "Checking...", false}};
    auto& item = prereqs.items[0];
    quickrop::apply_scan_update(item, {quickrop::ScanState::Pending,
                                       "Validating signed records..."});
    EXPECT_TRUE(item.pending);
    EXPECT_FALSE(item.ok);
    EXPECT_FALSE(prereqs.all_ok());
    quickrop::apply_scan_update(item, {quickrop::ScanState::Passed, "Checks passed"});
    EXPECT_FALSE(item.pending);
    EXPECT_TRUE(item.ok);
    EXPECT_FALSE(item.status_is_error);
    EXPECT_EQ(item.status, "Checks passed");
    EXPECT_TRUE(prereqs.all_ok());
}

TEST(LdnState, FailedSystemCheckReplacesPending) {
    quickrop::PrereqItem item;
    quickrop::apply_scan_update(item, {quickrop::ScanState::Pending,
                                       "Validating signed records..."});
    quickrop::apply_scan_update(item, {quickrop::ScanState::Failed,
                                       "Firmware signing material unavailable"});
    EXPECT_FALSE(item.pending);
    EXPECT_FALSE(item.ok);
    EXPECT_TRUE(item.status_is_error);
    EXPECT_EQ(item.status, "Firmware signing material unavailable");
}

TEST(LdnState, RejectsSkips) {
    EXPECT_TRUE(rejects_skips());
}

TEST(LdnState, ClosedIsTerminal) {
    EXPECT_TRUE(closed_is_terminal());
}

TEST(LdnState, AssociationCanBeLost) {
    EXPECT_TRUE(association_can_be_lost());
}

TEST(LdnState, RefusesSystemUpdateRequests) {
    EXPECT_TRUE(refuses_system_update_requests());
}

TEST(LdnState, PreservesApplicationRequests) {
    EXPECT_TRUE(preserves_application_requests());
}

TEST(LdnState, ParsesMinecraftGameAdvertisement) {
    using namespace quickrop::backend;
    std::array<uint8_t, 0xf0> data{};
    const std::string world = "Alex's World";
    const std::string version = "1.18.12";
    std::copy(world.begin(), world.end(), data.begin() + 0x30);
    std::copy(version.begin(), version.end(), data.begin() + 0xa0);
    const auto parsed = parse_advertised_group(GroupKind::Game, data);
    EXPECT_EQ(parsed.name, world);
    EXPECT_EQ(parsed.minecraft_version, version);
    EXPECT_EQ(parsed.minecraft_support, MinecraftSupport::Exact11812);
    EXPECT_EQ(advertised_game_version(data), version);
    EXPECT_EQ(advertised_game_version(std::span(data).first(0xa8)), version);
    data[0x30] = '\n';
    const std::string host = "Alex";
    std::copy(host.begin(), host.end(), data.begin() + 0x10);
    EXPECT_EQ(parse_advertised_group(GroupKind::Game, data).name, host);
    EXPECT_EQ(parse_advertised_group(GroupKind::Game,
                                     std::span(data).first(0xa8)).minecraft_support,
              MinecraftSupport::Unknown);
    data[0xa0 + 4] = 'x';
    EXPECT_EQ(advertised_game_version(data), "1.18x12");
    EXPECT_EQ(parse_advertised_group(GroupKind::Game, data).minecraft_support,
              MinecraftSupport::Unknown);
}

TEST(LdnState, ChecksTargetVersionBeforeSharing) {
    using namespace quickrop::backend;
    EXPECT_TRUE(below_update(MinecraftSupport::OlderThan11812,
                             UpdateVersion::Minecraft11812));
    EXPECT_TRUE(below_update(MinecraftSupport::OlderThan11812,
                             UpdateVersion::Minecraft12662));
    EXPECT_FALSE(below_update(MinecraftSupport::Exact11812,
                              UpdateVersion::Minecraft11812));
    EXPECT_TRUE(below_update(MinecraftSupport::Exact11812,
                             UpdateVersion::Minecraft12662));
    EXPECT_TRUE(below_update(MinecraftSupport::Between, UpdateVersion::Minecraft12662));
    EXPECT_FALSE(below_update(MinecraftSupport::Exact12662, UpdateVersion::Minecraft12662));
    EXPECT_FALSE(below_update(MinecraftSupport::NewerThan12662,
                              UpdateVersion::Minecraft12662));
    EXPECT_FALSE(below_update(MinecraftSupport::Unknown, UpdateVersion::Minecraft11812));
    EXPECT_FALSE(below_update(MinecraftSupport::Unknown, UpdateVersion::Minecraft12662));
}

TEST(LdnState, ParsesLcsVersionAndNicknameWithinBounds) {
    using namespace quickrop::backend;
    std::array<uint8_t, 0x100> data{};
    const std::string name = "Alex's Switch";
    std::copy(name.begin(), name.end(), data.begin() + 0x17);
    const std::string version = "1.19.20";
    std::copy(version.begin(), version.end(), data.begin() + 0xf0);
    const auto parsed = parse_advertised_group(GroupKind::Update, data);
    EXPECT_EQ(parsed.name, name);
    EXPECT_EQ(parsed.minecraft_version, version);
    EXPECT_EQ(parsed.minecraft_support, MinecraftSupport::Between);
    const auto truncated = parse_advertised_group(GroupKind::Update,
                                                   std::span(data).first(0xff));
    EXPECT_EQ(truncated.name, name);
    EXPECT_TRUE(truncated.minecraft_version.empty());
    EXPECT_EQ(truncated.minecraft_support, MinecraftSupport::Unknown);
    data[0xf0 + 2] = '\n';
    EXPECT_EQ(parse_advertised_group(GroupKind::Update, data).minecraft_support,
              MinecraftSupport::Unknown);
    EXPECT_EQ(classify_minecraft_version("1.26.62"), MinecraftSupport::Exact12662);
    EXPECT_EQ(classify_minecraft_version("1.26.63"), MinecraftSupport::NewerThan12662);
    EXPECT_EQ(classify_minecraft_version("1.18.12junk"), MinecraftSupport::Unknown);
}
