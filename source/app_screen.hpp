#pragma once

namespace quickrop {

enum class Screen {
    Home,
    SelectZip,
    SelectTarget,
    Share11812,
    Exploit,
    Share12662,
    Done,
};

constexpr int stage_index(Screen screen) {
    switch (screen) {
        case Screen::Share11812: return 0;
        case Screen::Exploit: return 1;
        case Screen::Share12662: return 2;
        case Screen::Home:
        case Screen::SelectZip:
        case Screen::SelectTarget:
        case Screen::Done: return -1;
    }
    return -1;
}

}
