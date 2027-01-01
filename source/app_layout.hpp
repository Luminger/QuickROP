#pragma once

#include <SDL.h>

#include <cstddef>

namespace quickrop {

inline constexpr int SCREEN_WIDTH = 1280;
inline constexpr int SCREEN_HEIGHT = 720;
inline constexpr int HEADER_HEIGHT = 64;
inline constexpr int FOOTER_HEIGHT = 48;

// One margin for the header, the title, the card, the buttons, and the footer, so
// nothing shifts sideways between screens.
inline constexpr int MARGIN = 64;
inline constexpr int TITLE_TOP = 84;
inline constexpr int NOTE_TOP = 122;
inline constexpr int CONTENT_TOP = 160;
inline constexpr int CONTENT_BOTTOM = 572;
inline constexpr int ACTION_TOP = 592;
inline constexpr int ACTION_HEIGHT = 56;
inline constexpr int ACTION_SIDE_WIDTH = 176;
inline constexpr int ACTION_CENTER_WIDTH = 448;

// Text sizes. Five steps, nothing below 16, so every label stays readable in handheld.
inline constexpr int TEXT_TITLE = 30;
inline constexpr int TEXT_LEAD = 22;
inline constexpr int TEXT_BODY = 20;
inline constexpr int TEXT_NOTE = 18;
inline constexpr int TEXT_SMALL = 16;

inline constexpr SDL_Rect kContentRect{MARGIN, CONTENT_TOP, SCREEN_WIDTH - MARGIN * 2,
                                       CONTENT_BOTTOM - CONTENT_TOP};
inline constexpr int kStageCardGap = 24;
inline constexpr int kStageCardWidth = (kContentRect.w - kStageCardGap) / 2;
inline constexpr SDL_Rect kStepsCardRect{kContentRect.x, kContentRect.y, kStageCardWidth,
                                         kContentRect.h};
inline constexpr SDL_Rect kProgressCardRect{kContentRect.x + kStageCardWidth + kStageCardGap,
                                            kContentRect.y, kStageCardWidth, kContentRect.h};
inline constexpr int kStageOrDividerY = kStepsCardRect.y + kStepsCardRect.h / 2;
inline constexpr SDL_Rect kBackButtonRect{MARGIN, ACTION_TOP, ACTION_SIDE_WIDTH,
                                          ACTION_HEIGHT};
inline constexpr SDL_Rect kCenterButtonRect{(SCREEN_WIDTH - ACTION_CENTER_WIDTH) / 2, ACTION_TOP,
                                            ACTION_CENTER_WIDTH, ACTION_HEIGHT};
inline constexpr SDL_Rect kAdvanceButtonRect{SCREEN_WIDTH - MARGIN - ACTION_SIDE_WIDTH,
                                             ACTION_TOP, ACTION_SIDE_WIDTH, ACTION_HEIGHT};

// The log overlay is a modal, so it takes most of the screen (over the header and
// footer) with a clear margin and its own Close control at the bottom middle.
inline constexpr SDL_Rect kLogCardRect{48, 36, SCREEN_WIDTH - 96, SCREEN_HEIGHT - 72};
inline constexpr int kLogLineHeight = 28;
inline constexpr SDL_Rect kLogCloseRect{(SCREEN_WIDTH - 220) / 2,
                                        kLogCardRect.y + kLogCardRect.h - 72, 220, 54};
inline constexpr int kLogBodyTop = kLogCardRect.y + 74;
inline constexpr int kLogBodyBottom = kLogCloseRect.y - 16;
inline constexpr int kLogVisibleLines = (kLogBodyBottom - kLogBodyTop) / kLogLineHeight;

// The target chooser's rows live inside kProgressCardRect. The view and touch
// targets share this layout.
inline constexpr int kTargetRowHeight = 64;
inline constexpr SDL_Rect kTargetListInner{kProgressCardRect.x + 20, kProgressCardRect.y + 72,
                                           kProgressCardRect.w - 40,
                                           kProgressCardRect.h - 88};

constexpr SDL_Rect target_row_rect(std::size_t visible_index) {
    return SDL_Rect{kTargetListInner.x,
                    kTargetListInner.y + static_cast<int>(visible_index) * kTargetRowHeight,
                    kTargetListInner.w, kTargetRowHeight};
}

// ZIP screen: pick the pack first (list on top), then set where it is written
// (destination bar at the bottom, with a button that opens the rename keyboard).
inline constexpr SDL_Rect kZipBarRect{MARGIN, CONTENT_BOTTOM - 60, SCREEN_WIDTH - MARGIN * 2, 60};
inline constexpr int kZipChangeWidth = 252;
inline constexpr SDL_Rect kZipChangeRect{SCREEN_WIDTH - MARGIN - 20 - kZipChangeWidth,
                                         kZipBarRect.y + 10, kZipChangeWidth, 40};
inline constexpr SDL_Rect kZipListRect{MARGIN, CONTENT_TOP, SCREEN_WIDTH - MARGIN * 2,
                                       (CONTENT_BOTTOM - 76) - CONTENT_TOP};
// Rows start below the card heading ("Available payloads").
inline constexpr int kZipListHeadingHeight = 44;
inline constexpr int kZipRowHeight = 64;

constexpr SDL_Rect zip_row_rect(std::size_t visible_index) {
    return SDL_Rect{kZipListRect.x + 20,
                    kZipListRect.y + kZipListHeadingHeight +
                        static_cast<int>(visible_index) * kZipRowHeight,
                    kZipListRect.w - 40, kZipRowHeight};
}

static_assert(kZipListHeadingHeight + 4 * kZipRowHeight < kZipListRect.h);

static_assert(kLogCardRect.y + kLogCardRect.h <= SCREEN_HEIGHT);
static_assert(kLogCloseRect.y + kLogCloseRect.h < kLogCardRect.y + kLogCardRect.h);
static_assert(kLogVisibleLines >= 12);
static_assert(kTargetListInner.h / kTargetRowHeight >= 5);
static_assert(kProgressCardRect.x + kProgressCardRect.w == SCREEN_WIDTH - MARGIN);
static_assert(kAdvanceButtonRect.x + kAdvanceButtonRect.w == SCREEN_WIDTH - MARGIN);
static_assert(kCenterButtonRect.x > kBackButtonRect.x + kBackButtonRect.w);
static_assert(kCenterButtonRect.x + kCenterButtonRect.w < kAdvanceButtonRect.x);
static_assert(ACTION_TOP + ACTION_HEIGHT < SCREEN_HEIGHT - FOOTER_HEIGHT);
static_assert(CONTENT_BOTTOM < ACTION_TOP);

inline constexpr SDL_Rect kConfirmCardRect{350, 250, 580, 220};
inline constexpr int kConfirmActionHeight = 74;
inline constexpr SDL_Rect kConfirmNoRect{
    kConfirmCardRect.x,
    kConfirmCardRect.y + kConfirmCardRect.h - kConfirmActionHeight,
    kConfirmCardRect.w / 2,
    kConfirmActionHeight,
};
inline constexpr SDL_Rect kConfirmYesRect{
    kConfirmNoRect.x + kConfirmNoRect.w,
    kConfirmNoRect.y,
    kConfirmCardRect.w - kConfirmNoRect.w,
    kConfirmActionHeight,
};

static_assert(kConfirmCardRect.y * 2 + kConfirmCardRect.h == SCREEN_HEIGHT);
static_assert(kConfirmNoRect.y >= kConfirmCardRect.y + 140);
static_assert(kConfirmNoRect.w == kConfirmYesRect.w);
static_assert(kConfirmNoRect.x == kConfirmCardRect.x);
static_assert(kConfirmNoRect.x + kConfirmNoRect.w == kConfirmYesRect.x);
static_assert(kConfirmYesRect.x + kConfirmYesRect.w == kConfirmCardRect.x + kConfirmCardRect.w);
static_assert(kConfirmNoRect.y + kConfirmNoRect.h == kConfirmCardRect.y + kConfirmCardRect.h);

}
