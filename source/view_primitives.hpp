#pragma once

#include "ui.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace quickrop::view_detail {

enum class ChipStyle { Plain, ChatCommand, Error };

inline void draw_command_chip(ui::Renderer& ui, int x, int y, int size,
                              const std::string& command, int width, int height,
                              ChipStyle style) {
    const ui::Palette& colors = ui.colors();
    const SDL_Rect chip{x, y - 2, width, height};
    const bool chat_command = style == ChipStyle::ChatCommand;
    const bool error = style == ChipStyle::Error;
    ui.fill_rounded(chip, error ? colors.error : colors.command, 4);
    if (chat_command) {
        ui.fill_rounded(SDL_Rect{chip.x, chip.y, 4, chip.h}, colors.accent_text, 2);
    }
    const ui::Color text_color = error ?
        (colors.dark ? ui::RGB(26, 26, 26) : ui::RGB(255, 255, 255)) :
        colors.command_text;
    ui.text(chip.x + 10 + (chat_command ? 4 : 0), y, command, size,
            text_color, ui::Align::Left, true);
}

// Keep labels proportional while paths use the monospace face, on one baseline.
inline void draw_description(ui::Renderer& ui, int x, int y, int size, const std::string& text,
                             ui::Color base, ui::Color path_color) {
    size_t pos = std::string::npos;
    for (std::string_view prefix : {"sdmc:", "user0:", "romfs:"}) {
        pos = std::min(pos, text.find(prefix));
    }
    if (pos == std::string::npos) {
        ui.text(x, y, text, size, base, ui::Align::Left, false, false);
        return;
    }
    const std::string label = text.substr(0, pos);
    const int mono_y = y + ui.font_ascent(size, false, false) -
                       ui.font_ascent(size, false, true);
    ui.text(x, y, label, size, base);
    ui.text(x + ui.text_width(label, size), mono_y, text.substr(pos), size,
            path_color, ui::Align::Left, false, true);
}

inline void radio_row(ui::Renderer& renderer, const SDL_Rect& row,
                      bool selected, bool focused, bool enabled) {
    const ui::Palette& colors = renderer.colors();
    if (selected || (focused && enabled)) {
        renderer.fill_rounded(row, colors.select, 10);
    }
    if (focused && enabled) renderer.stroke_rounded(row, colors.focus, 10, 3);
    const int radio_x = row.x + 26;
    const int radio_y = row.y + row.h / 2;
    const SDL_Rect radio{radio_x - 14, radio_y - 14, 28, 28};
    const ui::Color color = !enabled ? colors.disabled_text :
                            selected ? colors.accent_text : colors.radio;
    renderer.stroke_rounded(radio, color, 14, 2);
    if (selected) {
        renderer.fill_rounded(SDL_Rect{radio_x - 7, radio_y - 7, 14, 14}, colors.accent_text, 7);
    }
}


} // namespace quickrop::view_detail
