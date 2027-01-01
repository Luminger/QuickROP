#pragma once

#include "app_screen.hpp"
#include "peer_summary.hpp"
#include "stage_state.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

namespace quickrop {

enum class EntryRoute { Share11812, Exploit11812, Share12662, Done };

constexpr EntryRoute route_for_version(backend::MinecraftSupport version) {
    using backend::MinecraftSupport;
    switch (version) {
        case MinecraftSupport::OlderThan11812: return EntryRoute::Share11812;
        case MinecraftSupport::Exact11812: return EntryRoute::Exploit11812;
        case MinecraftSupport::Between: return EntryRoute::Share12662;
        case MinecraftSupport::Exact12662:
        case MinecraftSupport::NewerThan12662:
        case MinecraftSupport::Unknown: return EntryRoute::Done;
    }
    return EntryRoute::Done;
}

struct FlowOptions {
    EntryRoute route = EntryRoute::Share11812;
};

struct StageAdvance {
    std::string_view id;
    std::string_view label;
    bool primary;
};

constexpr StageAdvance stage_advance(bool complete) {
    return complete ? StageAdvance{"next", "Next", true} :
                      StageAdvance{"skip", "Skip", false};
}

constexpr std::optional<Screen> forward_screen(Screen screen, FlowOptions options) {
    switch (screen) {
        case Screen::Home: return Screen::SelectZip;
        case Screen::SelectZip: return Screen::SelectTarget;
        case Screen::SelectTarget:
            switch (options.route) {
                case EntryRoute::Share11812: return Screen::Share11812;
                case EntryRoute::Exploit11812: return Screen::Exploit;
                case EntryRoute::Share12662: return Screen::Share12662;
                case EntryRoute::Done: return Screen::Done;
            }
            return std::nullopt;
        case Screen::Share11812:
            return options.route == EntryRoute::Done ? Screen::Done :
                   options.route == EntryRoute::Share12662 ? Screen::Share12662 : Screen::Exploit;
        case Screen::Exploit: return options.route == EntryRoute::Done ? Screen::Done :
                                     Screen::Share12662;
        case Screen::Share12662: return Screen::Done;
        case Screen::Done: return std::nullopt;
    }
    return std::nullopt;
}

constexpr std::optional<Screen> back_screen(Screen screen) {
    switch (screen) {
        case Screen::Home: return std::nullopt;
        case Screen::SelectZip: return Screen::Home;
        case Screen::SelectTarget: return Screen::SelectZip;
        case Screen::Share11812: return Screen::SelectTarget;
        case Screen::Exploit: return Screen::Share11812;
        case Screen::Share12662: return Screen::Exploit;
        case Screen::Done: return Screen::Share12662;
    }
    return std::nullopt;
}

constexpr int focus_step_for_stick_y(int stick_y) {
    if (stick_y > 15000) return -1;
    if (stick_y < -15000) return 1;
    return 0;
}

constexpr int log_step_for_stick_y(int stick_y) {
    if (stick_y < -28000) return 3;
    if (stick_y < -14000) return 1;
    if (stick_y > 28000) return -3;
    if (stick_y > 14000) return -1;
    return 0;
}

constexpr int log_step_for_sticks_y(int left_y, int right_y) {
    const int left = log_step_for_stick_y(left_y);
    const int right = log_step_for_stick_y(right_y);
    const int left_strength = left < 0 ? -left : left;
    const int right_strength = right < 0 ? -right : right;
    return right_strength >= left_strength && right != 0 ? right : left;
}

constexpr int selection_focus_index(int current, int delta, bool vertical,
                                    std::span<const uint8_t> enabled, size_t rows) {
    if ((delta != -1 && delta != 1) ||
        rows > static_cast<size_t>(std::numeric_limits<int>::max() - 2) ||
        enabled.size() != rows + 2 || current < 0 ||
        static_cast<size_t>(current) >= enabled.size()) return current;
    const int back = static_cast<int>(rows);
    const int next = back + 1;
    if (vertical) {
        if (current >= back) {
            if (delta > 0) return current;
            for (int index = back - 1; index >= 0; --index) {
                if (enabled[index]) return index;
            }
            return current;
        }
        for (int index = current + delta; index >= 0 && index < back; index += delta) {
            if (enabled[index]) return index;
        }
        return delta > 0 ? (enabled[next] ? next : back) : current;
    }
    if (current < back) return current;
    const int destination = delta < 0 ? back : next;
    return enabled[destination] ? destination : current;
}

// ZIP screen focus: the pack rows, then the "Change folder" button, then Back and
// Next. Vertical walks rows -> folder -> back/next; horizontal toggles back/next.
// enabled has rows + 3 entries: folder, back, next after the rows.
constexpr int zip_focus_index(int current, int delta, bool vertical,
                              std::span<const uint8_t> enabled, size_t rows) {
    if ((delta != -1 && delta != 1) ||
        rows > static_cast<size_t>(std::numeric_limits<int>::max() - 3) ||
        enabled.size() != rows + 3 || current < 0 ||
        static_cast<size_t>(current) >= enabled.size()) return current;
    const int folder = static_cast<int>(rows);
    const int back = folder + 1;
    const int next = folder + 2;
    if (vertical) {
        if (delta > 0) {
            if (current < folder - 1) return current + 1;  // next row
            if (current < folder) return folder;           // last row -> folder
            if (current == folder) return back;            // folder -> back
            return current;                                // back/next stay
        }
        if (current >= back) return folder;                // back/next -> folder
        if (current == folder) return folder > 0 ? folder - 1 : folder;  // folder -> last row
        return current > 0 ? current - 1 : current;        // row up
    }
    if (current == back && delta > 0) return next;
    if (current == next && delta < 0) return back;
    return current;
}

constexpr bool active_stage(Screen screen, bool running, StageState state = StageState::Idle) {
    return stage_index(screen) >= 0 &&
           (running || (screen == Screen::Exploit && state == StageState::Scanning));
}

constexpr bool confirms_interruption(Screen screen, bool running,
                                     StageState state = StageState::Idle) {
    return active_stage(screen, running, state);
}

constexpr std::string_view stop_label(Screen screen) {
    return screen == Screen::Exploit ? "Stop Exploit" : "Stop Sharing";
}

struct StageControls {
    std::string_view center_id;
    std::string_view center_label;
    bool back_enabled;
    bool advance_enabled;
    bool center_enabled;
};

constexpr StageControls stage_controls(Screen screen, bool running, bool retry,
                                       bool can_retry) {
    if (active_stage(screen, running)) {
        return {"stop", stop_label(screen), false, false, true};
    }
    // Every stage starts on its own: a share on entry, the exploit when the host scan
    // verifies a game host. The only manual control is Retry after a failure or stop;
    // otherwise there is no center button at all.
    if (retry) {
        const std::string_view label = screen == Screen::Exploit ? "Retry Exploit" :
                                                                   "Retry Share";
        return {"retry", label, true, true, can_retry};
    }
    return {"", "", true, true, false};
}

inline constexpr size_t kSelectionRows = 5;
// The ZIP screen reserves a row for the destination bar, so it shows fewer entries.
inline constexpr size_t kZipRows = 4;

constexpr size_t page_for_row(size_t row, size_t page_rows = kSelectionRows) {
    return (row / page_rows) * page_rows;
}

constexpr int confirmation_focus_for_direction(int current, int direction, bool vertical) {
    if (vertical || (direction != -1 && direction != 1)) return current;
    return direction > 0 ? 1 : 0;
}

constexpr int screen_step_count(FlowOptions options) {
    switch (options.route) {
        case EntryRoute::Share11812: return 6;
        case EntryRoute::Exploit11812: return 5;
        case EntryRoute::Share12662: return 4;
        case EntryRoute::Done: return 3;
    }
    return 0;
}

constexpr int screen_step(Screen screen, FlowOptions options) {
    switch (screen) {
        case Screen::Home: return 1;
        case Screen::SelectZip: return 2;
        case Screen::SelectTarget: return 3;
        case Screen::Share11812: return options.route == EntryRoute::Share11812 ? 4 : 0;
        case Screen::Exploit: return options.route == EntryRoute::Share11812 ? 5 :
            options.route == EntryRoute::Exploit11812 ? 4 : 0;
        case Screen::Share12662: return options.route == EntryRoute::Share11812 ? 6 :
            options.route == EntryRoute::Exploit11812 ? 5 :
            options.route == EntryRoute::Share12662 ? 4 : 0;
        case Screen::Done: return 0;
    }
    return 0;
}

constexpr std::string_view focus_button(Screen screen) {
    switch (screen) {
        case Screen::Home: return "start";
        case Screen::SelectZip:
        case Screen::SelectTarget: return "back";
        // Share screens auto-start and have no Start button; fall back to Back when
        // the stage is blocked and nothing else claims focus.
        case Screen::Share11812: return "back";
        case Screen::Exploit: return "back";
        case Screen::Share12662: return "back";
        case Screen::Done: return "close";
    }
    return "back";
}

}
