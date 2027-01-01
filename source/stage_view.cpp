#include "stage_view.hpp"
#include "app_layout.hpp"
#include "view_primitives.hpp"

#include <algorithm>
#include <cmath>

namespace quickrop {
namespace {

constexpr int kCardPadX = 28;
constexpr int kCardPadY = 24;
constexpr int kHeadingGap = 40;
constexpr int kStepGap = 10;
constexpr int kLineHeight = 28;

struct Span {
    std::string text;
    char mark;
};

// Split "press {Start Session}" into runs the drawer can colour differently.
// The markers keep the strings readable where they are written.
std::vector<Span> split_marked(const std::string& text) {
    std::vector<Span> spans;
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        const char open = text[i];
        const char close = open == '{' ? '}' : open == '[' ? ']' : '\0';
        if (close == '\0') {
            plain.push_back(open);
            continue;
        }
        const size_t end = text.find(close, i + 1);
        if (end == std::string::npos) {
            plain.push_back(open);
            continue;
        }
        if (!plain.empty()) {
            spans.push_back({plain, ' '});
            plain.clear();
        }
        spans.push_back({text.substr(i + 1, end - i - 1), open});
        i = end;
    }
    if (!plain.empty()) spans.push_back({plain, ' '});
    return spans;
}

} // namespace

SDL_Rect StageView::card(const SDL_Rect& rect, std::string_view heading) {
    const ui::Palette& colors = renderer_.colors();
    renderer_.fill_rounded(rect, colors.surface, 12);
    renderer_.stroke_rounded(rect, colors.border, 12, 2);
    renderer_.text(rect.x + kCardPadX, rect.y + kCardPadY, heading, TEXT_NOTE, colors.muted);
    return SDL_Rect{rect.x + kCardPadX, rect.y + kCardPadY + kHeadingGap,
                    rect.w - kCardPadX * 2, rect.h - kCardPadY * 2 - kHeadingGap};
}

// Lays out one marked-up line as words, wrapping inside the card and drawing the
// marked runs on their own tinted chip. Returns the height it used.
int StageView::draw_marked_text(int x, int y, int width, const std::string& text, bool draw,
                                bool muted) {
    const ui::Palette& colors = renderer_.colors();
    const ui::Color word_color = muted ? colors.muted : colors.text;
    int cursor_x = x;
    int cursor_y = y;
    const auto wrap = [&](int advance) {
        if (cursor_x + advance <= x + width || cursor_x == x) return;
        cursor_x = x;
        cursor_y += kLineHeight;
    };
    for (const Span& span : split_marked(text)) {
        if (span.mark == ' ') {
            size_t pos = 0;
            while (pos < span.text.size()) {
                size_t end = span.text.find(' ', pos);
                if (end == std::string::npos) end = span.text.size();
                std::string word = span.text.substr(pos, end - pos);
                const bool trailing_space = end < span.text.size();
                if (word.empty()) {
                    pos = end + 1;
                    continue;
                }
                const int advance = renderer_.text_width(word, TEXT_BODY);
                wrap(advance);
                if (draw) renderer_.text(cursor_x, cursor_y, word, TEXT_BODY, word_color);
                cursor_x += advance;
                if (trailing_space) cursor_x += renderer_.text_width(" ", TEXT_BODY);
                pos = end + 1;
            }
            continue;
        }
        const int text_w = renderer_.text_width(span.text, TEXT_BODY, true);
        const int chip_w = text_w + 20 + (span.mark == '[' ? 4 : 0);
        wrap(chip_w);
        if (draw) {
            view_detail::draw_command_chip(renderer_, cursor_x, cursor_y, TEXT_BODY,
                span.text, chip_w, kLineHeight - 2,
                span.mark == '[' ? view_detail::ChipStyle::ChatCommand :
                                   view_detail::ChipStyle::Plain);
        }
        cursor_x += chip_w;
    }
    return cursor_y + kLineHeight - y;
}

void StageView::draw_steps(const std::vector<StepLine>& steps, const std::string& caution,
                           std::string_view heading, const SDL_Rect& rect) {
    const ui::Palette& colors = renderer_.colors();
    const SDL_Rect body = card(rect, heading);
    // Progress is tracked separately, so step instructions never change color.
    int y = body.y;
    for (size_t i = 0; i < steps.size(); ++i) {
        const StepLine& step = steps[i];
        const int text_x = body.x + 46;
        const int text_w = body.w - 46;
        const int height = draw_marked_text(text_x, y, text_w, step.text, false);
        const SDL_Rect badge{body.x, y + 1, 30, 30};
        renderer_.stroke_rounded(badge, colors.muted, 15, 2);
        // Center the number in the badge on both axes: Align::Center handles x, and
        // the font height centers y (text() places the glyph cell's top at the y given).
        const int number_y = badge.y + (badge.h - renderer_.font_height(TEXT_SMALL, true)) / 2;
        renderer_.text(badge.x + badge.w / 2, number_y, std::to_string(i + 1), TEXT_SMALL,
                  colors.muted, ui::Align::Center, true);
        draw_marked_text(text_x, y, text_w, step.text, true, false);
        y += height + kStepGap;
    }
    if (!caution.empty()) {
        renderer_.text_wrapped(body.x, body.y + body.h - 24, body.w, caution, TEXT_NOTE,
                          colors.muted, 4);
    }
}

void StageView::draw_or_methods(std::string_view heading, const std::string& label_a,
                                const std::string& text_a, const std::string& label_b,
                                const std::string& text_b) {
    const ui::Palette& colors = renderer_.colors();
    const SDL_Rect body = card(kStepsCardRect, heading);
    const auto method = [&](int top, const std::string& label, const std::string& text) {
        renderer_.text(body.x, top, label, TEXT_SMALL, colors.accent_text, ui::Align::Left, true);
        draw_marked_text(body.x, top + 30, body.w, text, true);
    };
    method(body.y + 8, label_a, text_a);
    const int divider_y = kStageOrDividerY;
    const int word_w = renderer_.text_width("OR", TEXT_SMALL, true);
    const int gap = 16;
    const int cx = body.x + body.w / 2;
    renderer_.fill_rounded(SDL_Rect{body.x, divider_y, body.w / 2 - word_w / 2 - gap, 1},
                      colors.hairline, 0);
    renderer_.fill_rounded(SDL_Rect{cx + word_w / 2 + gap, divider_y,
                               body.w / 2 - word_w / 2 - gap, 1}, colors.hairline, 0);
    renderer_.text(cx, divider_y - renderer_.font_height(TEXT_SMALL, true) / 2,
                   "OR", TEXT_SMALL, colors.muted, ui::Align::Center, true);
    method(divider_y + 20, label_b, text_b);
}

void StageView::draw_phases(const std::vector<PhaseLine>& phases) {
    const ui::Palette& colors = renderer_.colors();
    const SDL_Rect body = card(kProgressCardRect, "Progress");
    int y = body.y;
    const int text_x = body.x + 42;
    const int text_w = body.w - 42;
    for (const PhaseLine& phase : phases) {
        // A phase label may name a chat command in [...]; draw it as marked text so
        // the command gets the same chip the step checklist uses. Measure first so a
        // wrapped label does not overlap the next row.
        const int height = draw_marked_text(text_x, y, text_w, phase.text, false);
        const int center_y = y + 14;
        if (phase.current) {
            activity_view_.spinner(body.x + 14, center_y, 26);
        } else if (phase.done) {
            renderer_.image("romfs:/icons/status_ok.png", body.x + 14, center_y, 26);
        } else if (phase.stopped) {
            renderer_.image("romfs:/icons/status_error.png", body.x + 14, center_y, 26);
        } else {
            renderer_.fill_rounded(SDL_Rect{body.x + 9, center_y - 5, 10, 10}, colors.thumb, 5);
        }
        draw_marked_text(text_x, y, text_w, phase.text, true, !(phase.done || phase.current));
        y += std::max(38, height + kStepGap);
    }
}

void StageView::draw_unavailable(const std::string& reason) {
    const ui::Palette& colors = renderer_.colors();
    const SDL_Rect body = card(kProgressCardRect, "Progress");
    renderer_.text(body.x, body.y, "Unavailable", TEXT_LEAD, colors.error, ui::Align::Left, true);
    renderer_.text_wrapped(body.x, body.y + 40, body.w, reason, TEXT_NOTE, colors.muted, 6);
}

} // namespace quickrop
