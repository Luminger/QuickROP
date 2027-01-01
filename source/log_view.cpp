#include "step_views.hpp"
#include "app_layout.hpp"
#include "log_line.hpp"

#include <algorithm>
#include <ctime>
#include <string_view>

namespace quickrop {

namespace {

// Full words, padded to the width of the longest, so the message column lines up
// and the level never looks cut off.
constexpr std::string_view log_tone_tag(LogTone tone) {
    switch (tone) {
        case LogTone::Info: return "INFO ";
        case LogTone::Warn: return "WARN ";
        case LogTone::Error: return "ERROR";
    }
    return "INFO ";
}

// "2026-12-25 16:44:07Z INFO " -- timestamp and level only. The gap to the message
// is added in pixels at draw time, so trailing-space trimming cannot swallow it.
std::string log_prefix(const LogLine& line) {
    char stamp[24] = "0000-00-00 00:00:00";
    std::tm tm{};
    const std::time_t at = line.at;
#if defined(_WIN32)
    gmtime_s(&tm, &at);
#else
    gmtime_r(&at, &tm);
#endif
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
    std::string prefix(stamp);
    prefix += "Z ";
    prefix.append(log_tone_tag(line.tone));
    return prefix;
}

struct LogColumns {
    int message_x;
    int wrap_columns;
};

LogColumns log_columns(ui::Renderer& renderer) {
    const int left = kLogCardRect.x + 32;
    const int right = kLogCardRect.x + kLogCardRect.w - 40;
    const int char_width = std::max(1, renderer.text_width("00", TEXT_NOTE, false, true) -
                                      renderer.text_width("0", TEXT_NOTE, false, true));
    const int prefix_width = renderer.text_width(log_prefix(LogLine{}), TEXT_NOTE, false, true);
    const int message_x = left + prefix_width + char_width;
    return {message_x, std::max(8, (right - message_x) / char_width)};
}

} // namespace

void LogView::prewarm() {
    const std::vector<LogLine> lines(kLogVisibleLines + 1, {"", LogTone::Info, 0});
    draw({"Execution log", "sdmc:/QuickROP/logs", lines, 1});
}

int LogView::visible_lines(const std::vector<LogLine>& lines) {
    const int glyph_height = renderer_.font_height(TEXT_NOTE, false, true);
    const int capacity = 1 + (kLogBodyBottom - kLogBodyTop - glyph_height) / kLogLineHeight;
    const size_t columns = static_cast<size_t>(log_columns(renderer_).wrap_columns);
    int rows = 0;
    int count = 0;
    for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
        const size_t needed = for_each_log_row(line->text, columns,
                                               [](std::string_view) {});
        if (needed > static_cast<size_t>(capacity - rows)) break;
        rows += static_cast<int>(needed);
        ++count;
    }
    return std::max(1, count);
}

void LogView::draw(const LogModel& model) {
    const ui::Palette& colors = renderer_.colors();
    renderer_.fill_rounded(SDL_Rect{0, 0, SCREEN_WIDTH, SCREEN_HEIGHT}, colors.overlay, 0);
    const SDL_Rect card = kLogCardRect;
    renderer_.fill_rounded(card, colors.surface, 14);
    renderer_.stroke_rounded(card, colors.border, 14, 2);
    renderer_.text(card.x + 32, card.y + 22, model.title, 24, colors.text, ui::Align::Left, true);
    const int path_right = card.x + card.w - 32;
    if (model.path.empty()) {
        renderer_.text(path_right, card.y + 30, "Execution log starts when a stage runs.",
                       TEXT_SMALL, colors.muted, ui::Align::Right, false, true);
    } else {
        renderer_.text(path_right, card.y + 30, model.path, TEXT_SMALL, colors.text,
                       ui::Align::Right, false, true);
        const int path_width = renderer_.text_width(model.path, TEXT_SMALL, false, true);
        renderer_.text(path_right - path_width, card.y + 30, "File: ", TEXT_SMALL,
                       colors.muted, ui::Align::Right, false, true);
    }
    renderer_.fill_rounded(SDL_Rect{card.x + 32, card.y + 60, card.w - 64, 1}, colors.hairline, 0);

    // The scrollbar lives in a reserved gutter on the right; the text stops before it
    // so a wrapped line never runs under the bar.
    const int scrollbar_x = card.x + card.w - 28;
    const int text_right = scrollbar_x - 12;
    const SDL_Rect body{card.x + 32, kLogBodyTop, text_right - (card.x + 32),
                        kLogBodyBottom - kLogBodyTop};
    const LogColumns columns = log_columns(renderer_);
    const int glyph_height = renderer_.font_height(TEXT_NOTE, false, true);
    renderer_.clip(body);
    if (model.lines.empty()) {
        renderer_.text(body.x, body.y, "No output yet.", TEXT_NOTE, colors.muted, ui::Align::Left,
                  false, true);
    } else {
        int y = body.y;
        const int total = static_cast<int>(model.lines.size());
        for (int i = std::clamp(model.first_visible, 0, std::max(0, total - 1));
             i < total && y + glyph_height <= body.y + body.h; ++i) {
            const LogLine& line = model.lines[i];
            const ui::Color color = line.tone == LogTone::Error ? colors.error :
                                    line.tone == LogTone::Warn ? colors.accent_text :
                                    colors.text;
            bool first_row = true;
            // Continuations align beneath the message, not beneath the timestamp.
            for_each_log_row(line.text, columns.wrap_columns, [&](std::string_view chunk) {
                if (y + glyph_height > body.y + body.h) return;
                if (first_row) {
                    renderer_.text(body.x, y, log_prefix(line), TEXT_NOTE, colors.muted,
                                   ui::Align::Left, false, true);
                    first_row = false;
                }
                renderer_.text(columns.message_x, y, chunk, TEXT_NOTE, color,
                               ui::Align::Left, false, true);
                y += kLogLineHeight;
            });
        }
    }
    renderer_.clear_clip();

    const int total = static_cast<int>(model.lines.size());
    const int visible = visible_lines(model.lines);
    if (total > visible) {
        const SDL_Rect track{scrollbar_x, body.y, 6, body.h};
        renderer_.fill_rounded(track, colors.track, 2);
        const int thumb_h = std::max(40, track.h * visible / total);
        const int max_top = total - visible;
        const int offset = (track.h - thumb_h) * std::clamp(model.first_visible, 0, max_top) /
                           std::max(1, max_top);
        renderer_.fill_rounded(SDL_Rect{track.x, track.y + offset, track.w, thumb_h},
                          colors.thumb, 2);
    }

    // Bottom bar: a single focused Close button in the middle. No key hints -- the
    // button, B, X, and touch all close it.
    const SDL_Rect close = kLogCloseRect;
    renderer_.fill_rounded(close, colors.accent, 12);
    renderer_.stroke_rounded(close, colors.accent_text, 12, 2);
    renderer_.stroke_rounded(SDL_Rect{close.x - 5, close.y - 5, close.w + 10, close.h + 10},
                        colors.focus, 17, 3);
    renderer_.text(close.x + close.w / 2, close.y + (close.h - renderer_.font_height(TEXT_LEAD, true)) / 2,
              "Close", TEXT_LEAD, colors.on_accent, ui::Align::Center, true);
}

} // namespace quickrop
