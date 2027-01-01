#include "screen_flow.hpp"
#include "stage_copy.hpp"
#include "startup_mounts.hpp"
#include "text_cache_limit.hpp"

#include <gtest/gtest.h>
#include <array>
#include <string>
#include <string_view>
#include <type_traits>

bool check_startup_mounts() {
    const auto check = [](bool romfs_ok, bool initially_available, bool mount_ok,
                          bool later_available, quickrop::MountFailure expected,
                          int expected_mounts, int expected_exits) {
        int probes = 0;
        int mounts = 0;
        int romfs_exits = 0;
        int sd_exits = 0;
        const auto failure = quickrop::start_mounts(
            [&] { return romfs_ok; },
            [&] { ++mounts; return mount_ok; },
            [&] { return ++probes == 1 ? initially_available : later_available; },
            [&] { ++romfs_exits; },
            [&] { ++sd_exits; });
        return failure == expected && mounts == expected_mounts &&
               romfs_exits == expected_exits && sd_exits == expected_exits;
    };
    using quickrop::MountFailure;
    return check(false, false, false, false, MountFailure::Romfs, 0, 0) &&
           check(true, true, false, true, MountFailure::None, 0, 0) &&
           check(true, false, true, true, MountFailure::None, 1, 0) &&
           check(true, false, false, true, MountFailure::None, 1, 0) &&
           check(true, false, false, false, MountFailure::Sd, 1, 1) &&
           check(true, false, true, false, MountFailure::Sd, 1, 1) &&
           check(true, true, false, false, MountFailure::Sd, 0, 1);
}

bool check_stage_copy() {
    using quickrop::StageBlock;
    const std::string reset =
        "This stage cannot run on the patchlevel of the selected console. "
        "A factory reset is required as titles cannot be downgraded on Switch.";
    return quickrop::stage_block_message(StageBlock::None, "").empty() &&
           quickrop::stage_block_message(StageBlock::NoTarget, "").find("select a console") !=
               std::string::npos &&
           quickrop::stage_block_message(StageBlock::TooNew11812, "1.19.20") ==
               "Minecraft 1.19.20 is newer than 1.18.12. " + reset &&
           quickrop::stage_block_message(StageBlock::Needs11812, "") ==
               "QuickROP needs Minecraft 1.18.12. " + reset &&
           quickrop::stage_block_message(StageBlock::TooNew12662, "") ==
               "Minecraft is newer than 1.26.62. " + reset &&
           quickrop::stage_block_message(StageBlock::Already12662, "").find(
               "No update is needed") != std::string::npos;
}

bool check_stage_controls() {
    using quickrop::Screen;
    const auto sharing = quickrop::stage_controls(Screen::Share11812, true, false, false);
    const auto exploiting = quickrop::stage_controls(Screen::Exploit, true, false, false);
    // A share that is not running shows no Start button: only Retry after a failure.
    const auto share_idle = quickrop::stage_controls(Screen::Share12662, false, false, true);
    const auto share_retry = quickrop::stage_controls(Screen::Share12662, false, true, true);
    // The exploit auto-starts once the host is verified, so idle shows no center button.
    const auto exploit_idle = quickrop::stage_controls(Screen::Exploit, false, false, true);
    const auto retry = quickrop::stage_controls(Screen::Exploit, false, true, true);
    return std::string(sharing.center_id) == "stop" &&
           std::string(sharing.center_label) == "Stop Sharing" &&
           !sharing.back_enabled && !sharing.advance_enabled && sharing.center_enabled &&
           std::string(exploiting.center_id) == "stop" &&
           std::string(exploiting.center_label) == "Stop Exploit" &&
           !exploiting.back_enabled && !exploiting.advance_enabled &&
           exploiting.center_enabled && share_idle.center_id.empty() &&
           share_idle.back_enabled && share_idle.advance_enabled && !share_idle.center_enabled &&
           std::string(share_retry.center_id) == "retry" &&
           std::string(share_retry.center_label) == "Retry Share" &&
           share_retry.back_enabled && share_retry.center_enabled &&
           exploit_idle.center_id.empty() && !exploit_idle.center_enabled &&
           std::string(retry.center_id) == "retry" &&
           std::string(retry.center_label) == "Retry Exploit" &&
           retry.back_enabled && retry.advance_enabled && retry.center_enabled;
}

TEST(ScreenFlow, StartupMounts) {
    EXPECT_TRUE(check_startup_mounts());
}

TEST(ScreenFlow, StageControls) {
    EXPECT_TRUE(check_stage_controls());
}

TEST(ScreenFlow, LabelsAreStringViews) {
    static_assert(std::is_same_v<decltype(quickrop::stage_advance(true).id), std::string_view>);
    static_assert(std::is_same_v<decltype(quickrop::stage_controls(
                      quickrop::Screen::Exploit, false, false, true).center_id), std::string_view>);
    static_assert(std::is_same_v<decltype(quickrop::focus_button(
                      quickrop::Screen::Home)), std::string_view>);
}

TEST(ScreenFlow, StageCopy) {
    EXPECT_TRUE(check_stage_copy());
}

TEST(ScreenFlow, InputThresholdsAndCacheBounds) {
    static_assert(!quickrop::ui::text_cache_needs_eviction(0, 0, 1));
    static_assert(quickrop::ui::text_cache_needs_eviction(
        quickrop::ui::kTextTextureCountMax, 0, 1));
    static_assert(quickrop::ui::text_cache_needs_eviction(
        1, quickrop::ui::kTextTextureBytesMax, 1));
    static_assert(!quickrop::ui::text_cache_needs_eviction(
        1, quickrop::ui::kTextTextureBytesMax - 1, 1));
    static_assert(quickrop::focus_step_for_stick_y(0) == 0);
    static_assert(quickrop::focus_step_for_stick_y(15000) == 0);
    static_assert(quickrop::focus_step_for_stick_y(15001) == -1);
    static_assert(quickrop::focus_step_for_stick_y(-15001) == 1);
    static_assert(quickrop::log_step_for_stick_y(0) == 0);
    static_assert(quickrop::log_step_for_stick_y(14000) == 0);
    static_assert(quickrop::log_step_for_stick_y(14001) == -1);
    static_assert(quickrop::log_step_for_stick_y(28001) == -3);
    static_assert(quickrop::log_step_for_stick_y(-14001) == 1);
    static_assert(quickrop::log_step_for_stick_y(-28001) == 3);
    static_assert(quickrop::log_step_for_sticks_y(0, 0) == 0);
    static_assert(quickrop::log_step_for_sticks_y(-14001, 0) == 1);
    static_assert(quickrop::log_step_for_sticks_y(0, 28001) == -3);
    static_assert(quickrop::log_step_for_sticks_y(-28001, 14001) == 3);
    static_assert(quickrop::log_step_for_sticks_y(-14001, 14001) == -1);
}

TEST(ScreenFlow, ForwardSkipsButBackWalksEveryStage) {
    using quickrop::Screen;
    using quickrop::FlowOptions;
    using quickrop::EntryRoute;
    constexpr std::array cases{
        FlowOptions{EntryRoute::Share11812}, FlowOptions{EntryRoute::Exploit11812},
        FlowOptions{EntryRoute::Share12662}, FlowOptions{EntryRoute::Done},
    };
    for (const FlowOptions options : cases) {
        const EntryRoute route = options.route;
        Screen screen = Screen::Home;
        int step = 1;
        while (screen != Screen::Done) {
            ASSERT_LE(step, 6);
            EXPECT_EQ(quickrop::screen_step(screen, options), step);
            const auto next = quickrop::forward_screen(screen, options);
            ASSERT_TRUE(next.has_value());
            screen = *next;
            ++step;
        }
        Screen previous = Screen::Done;
        for (const Screen expected : {Screen::Share12662, Screen::Exploit,
                                      Screen::Share11812, Screen::SelectTarget,
                                      Screen::SelectZip, Screen::Home}) {
            EXPECT_EQ(quickrop::back_screen(previous), expected);
            previous = expected;
        }
        EXPECT_EQ(step - 1, quickrop::screen_step_count(options));
        EXPECT_FALSE(quickrop::forward_screen(Screen::Done, options).has_value());
        EXPECT_FALSE(quickrop::back_screen(Screen::Home).has_value());
        EXPECT_EQ(quickrop::back_screen(Screen::SelectTarget), Screen::SelectZip);
        EXPECT_EQ(quickrop::forward_screen(Screen::Home, options), Screen::SelectZip);
        EXPECT_EQ(quickrop::forward_screen(Screen::SelectZip, options), Screen::SelectTarget);
        EXPECT_EQ(quickrop::forward_screen(Screen::SelectTarget, options),
                  route == EntryRoute::Share11812 ? Screen::Share11812 :
                  route == EntryRoute::Exploit11812 ? Screen::Exploit :
                  route == EntryRoute::Share12662 ? Screen::Share12662 : Screen::Done);
        EXPECT_EQ(quickrop::forward_screen(Screen::Share11812, options),
                  route == EntryRoute::Done ? Screen::Done :
                  route == EntryRoute::Share12662 ? Screen::Share12662 : Screen::Exploit);
        EXPECT_EQ(quickrop::forward_screen(Screen::Exploit, options),
                  route == EntryRoute::Done ? Screen::Done : Screen::Share12662);
        EXPECT_EQ(quickrop::forward_screen(Screen::Share12662, options), Screen::Done);
        EXPECT_EQ(quickrop::screen_step(Screen::SelectZip, options), 2);
        EXPECT_EQ(quickrop::screen_step(Screen::Share11812, options),
                  route == EntryRoute::Share11812 ? 4 : 0);
    }
    using quickrop::backend::MinecraftSupport;
    static_assert(quickrop::route_for_version(MinecraftSupport::OlderThan11812) ==
                  EntryRoute::Share11812);
    static_assert(quickrop::route_for_version(MinecraftSupport::Exact11812) ==
                  EntryRoute::Exploit11812);
    static_assert(quickrop::route_for_version(MinecraftSupport::Between) ==
                  EntryRoute::Share12662);
    static_assert(quickrop::route_for_version(MinecraftSupport::Exact12662) == EntryRoute::Done);
    static_assert(quickrop::route_for_version(MinecraftSupport::NewerThan12662) == EntryRoute::Done);
    static_assert(quickrop::route_for_version(MinecraftSupport::Unknown) == EntryRoute::Done);
}

TEST(ScreenFlow, SelectionFocusSkipsDisabledButtons) {
    constexpr std::array<uint8_t, 4> two_rows{1, 1, 1, 1};
    constexpr std::array<uint8_t, 4> no_next{1, 1, 1, 0};
    constexpr std::array<uint8_t, 5> disabled_row{1, 0, 1, 1, 1};
    const auto focus = [](int current, int delta, bool vertical, const auto& enabled) {
        return quickrop::selection_focus_index(current, delta, vertical, enabled,
                                               enabled.size() - 2);
    };
    EXPECT_EQ(focus(0, 1, true, two_rows), 1);
    EXPECT_EQ(focus(1, 1, true, two_rows), 3);
    EXPECT_EQ(focus(3, -1, true, two_rows), 1);
    EXPECT_EQ(focus(0, -1, true, two_rows), 0);
    EXPECT_EQ(focus(3, 1, true, two_rows), 3);
    EXPECT_EQ(focus(1, -1, false, two_rows), 1);
    EXPECT_EQ(focus(3, -1, false, two_rows), 2);
    EXPECT_EQ(focus(2, 1, false, two_rows), 3);
    EXPECT_EQ(focus(1, 1, true, no_next), 2);
    EXPECT_EQ(focus(2, 1, false, no_next), 2);
    EXPECT_EQ(focus(0, 1, true, disabled_row), 2);
    EXPECT_EQ(focus(4, -1, true, disabled_row), 2);
}

TEST(ScreenFlow, ZipFocusTraversesFolderAndActions) {
    constexpr std::array<uint8_t, 5> zip{1, 1, 1, 1, 1};
    const auto zfocus = [](int current, int delta, bool vertical, const auto& enabled) {
        return quickrop::zip_focus_index(current, delta, vertical, enabled,
                                         enabled.size() - 3);
    };
    EXPECT_EQ(zfocus(0, 1, true, zip), 1);
    EXPECT_EQ(zfocus(1, 1, true, zip), 2);
    EXPECT_EQ(zfocus(2, 1, true, zip), 3);
    EXPECT_EQ(zfocus(3, 1, true, zip), 3);
    EXPECT_EQ(zfocus(3, 1, false, zip), 4);
    EXPECT_EQ(zfocus(4, -1, false, zip), 3);
    EXPECT_EQ(zfocus(3, -1, true, zip), 2);
    EXPECT_EQ(zfocus(2, -1, true, zip), 1);
    EXPECT_EQ(zfocus(0, -1, true, zip), 0);
}

TEST(ScreenFlow, StageActionsAndConfirmationPolicy) {
    using quickrop::Screen;
    const auto pending_stage = quickrop::stage_advance(false);
    const auto completed_stage = quickrop::stage_advance(true);
    EXPECT_EQ(pending_stage.id, "skip");
    EXPECT_EQ(pending_stage.label, "Skip");
    EXPECT_FALSE(pending_stage.primary);
    EXPECT_EQ(completed_stage.id, "next");
    EXPECT_EQ(completed_stage.label, "Next");
    EXPECT_TRUE(completed_stage.primary);
    EXPECT_EQ(quickrop::focus_button(Screen::Home), "start");
    // Share screens auto-start, so their fallback focus is Back, not a Start button.
    EXPECT_EQ(quickrop::focus_button(Screen::Share11812), "back");
    EXPECT_EQ(quickrop::focus_button(Screen::Share12662), "back");
    EXPECT_EQ(quickrop::focus_button(Screen::Done), "close");
    EXPECT_EQ(quickrop::focus_button(Screen::Exploit), "back");
    EXPECT_EQ(quickrop::stage_index(Screen::Exploit), 1);
    EXPECT_EQ(quickrop::stage_index(Screen::SelectZip), -1);
    EXPECT_EQ(quickrop::stage_index(Screen::Home), -1);
    EXPECT_TRUE(quickrop::confirms_interruption(Screen::Share11812, true));
    EXPECT_TRUE(quickrop::confirms_interruption(Screen::Share12662, true));
    EXPECT_TRUE(quickrop::confirms_interruption(Screen::Exploit, true));
    EXPECT_TRUE(quickrop::confirms_interruption(Screen::Exploit, false,
                                                quickrop::StageState::Scanning));
    EXPECT_FALSE(quickrop::confirms_interruption(Screen::Share11812, false,
                                                 quickrop::StageState::Scanning));
    EXPECT_FALSE(quickrop::confirms_interruption(Screen::Share11812, false));
    EXPECT_FALSE(quickrop::confirms_interruption(Screen::Exploit, false));
    EXPECT_FALSE(quickrop::confirms_interruption(Screen::SelectZip, true));
    EXPECT_EQ(quickrop::confirmation_focus_for_direction(1, -1, false), 0);
    EXPECT_EQ(quickrop::confirmation_focus_for_direction(0, 1, false), 1);
    EXPECT_EQ(quickrop::confirmation_focus_for_direction(1, 1, true), 1);
    EXPECT_EQ(quickrop::page_for_row(0), size_t{0});
    EXPECT_EQ(quickrop::page_for_row(4), size_t{0});
    EXPECT_EQ(quickrop::page_for_row(5), size_t{5});
    EXPECT_EQ(quickrop::page_for_row(12), size_t{10});
}
