#include "activity_view.hpp"
#include "app_layout.hpp"
#include "scope_exit.hpp"
#include "screen_render.hpp"
#include "step_views.hpp"
#include "text_cache_limit.hpp"
#include "ui.hpp"
#include "view_primitives.hpp"

#include <gtest/gtest.h>
#include <SDL.h>
#include <SDL_image.h>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unistd.h>
#include <vector>

static_assert(std::variant_size_v<quickrop::ScreenModel> == 6);
static_assert(quickrop::kStageOrDividerY ==
              quickrop::kStepsCardRect.y + quickrop::kStepsCardRect.h / 2);
static_assert(std::is_constructible_v<quickrop::DoneView, quickrop::ui::Renderer&,
                                      quickrop::StageView&>);
static_assert(!std::is_constructible_v<quickrop::DoneView, quickrop::ui::Renderer&,
                                       quickrop::ActivityView&, quickrop::StageView&>);

namespace {

bool prepare_fonts(const std::filesystem::path& directory) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path source = fs::current_path() / "romfs/fonts";
    const fs::path destination = directory / "romfs:/fonts";
    fs::create_directories(destination, error);
    if (error) return false;
    fs::copy_file(source / "Roboto-Regular.ttf", destination / "Roboto-Regular.ttf", error);
    if (error) return false;
    fs::copy_file(source / "RobotoMono-Regular.ttf",
                  destination / "RobotoMono-Regular.ttf", error);
    return !error;
}

bool check_cache() {
    namespace fs = std::filesystem;
    char template_path[] = "/tmp/quickrop-ui-cache-XXXXXX";
    const char* root = mkdtemp(template_path);
    if (!root || !prepare_fonts(root)) return false;
    const fs::path original = fs::current_path();
    const auto cleanup = quickrop::ScopeExit{[original, root] {
        std::error_code error;
        fs::current_path(original, error);
        fs::remove_all(root, error);
    }};
    std::error_code error;
    fs::current_path(root, error);
    if (error || SDL_setenv("SDL_VIDEODRIVER", "dummy", 1) != 0 ||
        SDL_setenv("SDL_RENDER_DRIVER", "software", 1) != 0) return false;

    quickrop::ui::Renderer renderer;
    if (!renderer.init() || renderer.text_width("sample", 18) <= 0) {
        std::cerr << "SDL text renderer: " << SDL_GetError() << '\n';
        return false;
    }
    const std::string command = "ldn_mitm";
    const std::string suffix = " must not be present; disable it and reboot";
    const int chip_width = renderer.text_width(command, quickrop::TEXT_NOTE, true) + 20;
    const int status_width = chip_width + renderer.text_width(suffix, quickrop::TEXT_NOTE);
    if (status_width > quickrop::kContentRect.w - 520 - 32) return false;
    quickrop::view_detail::draw_command_chip(renderer, 0, 0, quickrop::TEXT_NOTE,
        command, chip_width, 26, quickrop::view_detail::ChipStyle::Error);
    renderer.set_dark(true);
    quickrop::view_detail::draw_command_chip(renderer, 0, 0, quickrop::TEXT_NOTE,
        command, chip_width, 26, quickrop::view_detail::ChipStyle::Error);
    renderer.set_dark(false);
    quickrop::LogView log(renderer);
    std::vector<quickrop::LogLine> lines(18, {"short", quickrop::LogTone::Info, 0});
    if (log.visible_lines(lines) != quickrop::kLogVisibleLines) return false;
    lines.back().text = std::string(100, 'a');
    if (log.visible_lines(lines) != quickrop::kLogVisibleLines - 1) return false;
    const auto color = quickrop::ui::RGB(40, 40, 40);
    renderer.begin_frame(quickrop::ui::RGB(255, 255, 255));
    for (std::size_t i = 0; i < quickrop::ui::kTextTextureCountMax; ++i) {
        renderer.text(0, 0, "item-" + std::to_string(i), 18, color);
    }
    if (renderer.text_cache_entries() != quickrop::ui::kTextTextureCountMax ||
        renderer.text_texture_creations() != quickrop::ui::kTextTextureCountMax) return false;
    renderer.text(0, 0, "item-0", 18, color);
    renderer.text(0, 0, "item-256", 18, color);
    renderer.text(0, 0, "item-1", 18, color);
    if (renderer.text_cache_entries() != quickrop::ui::kTextTextureCountMax ||
        renderer.text_texture_creations() != quickrop::ui::kTextTextureCountMax + 2) return false;

    const std::string wide(240, 'W');
    renderer.text(0, 0, wide + "-0", 28, color);
    const std::size_t after_first = renderer.text_texture_creations();
    for (int i = 1; i < 20; ++i) {
        renderer.text(0, 0, wide + "-" + std::to_string(i), 28, color);
    }
    if (renderer.text_cache_bytes() > quickrop::ui::kTextTextureBytesMax ||
        renderer.text_cache_entries() > quickrop::ui::kTextTextureCountMax ||
        renderer.text_texture_creations() != after_first + 19) return false;
    renderer.text(0, 0, wide + "-0", 28, color);
    if (renderer.text_texture_creations() != after_first + 20) return false;
    renderer.present();
    renderer.set_dark(true);
    log.prewarm();
    const std::size_t dark_shapes = renderer.shape_cache_entries();
    if (dark_shapes == 0) return false;
    log.prewarm();
    if (renderer.shape_cache_entries() != dark_shapes) return false;
    renderer.set_dark(false);
    log.prewarm();
    if (renderer.shape_cache_entries() <= dark_shapes) return false;
    renderer.shutdown();
    if (renderer.text_cache_entries() != 0 || renderer.text_cache_bytes() != 0 ||
        renderer.text_texture_creations() != 0 || renderer.shape_cache_entries() != 0)
        return false;
    if (!renderer.init()) return false;
    renderer.text(0, 0, "reinitialized", 18, color);
    const bool recreated = renderer.text_cache_entries() == 1 &&
                           renderer.text_texture_creations() == 1;
    renderer.shutdown();
    return recreated;
}

}

TEST(UiCache, Cache) {
    EXPECT_TRUE(check_cache());
}

TEST(UiCache, SwitchPromptsDecodeAtSourceSize) {
    constexpr std::array<std::string_view, 7> names{
        "A", "B", "X", "Y", "plus", "minus", "stick_r",
    };
    for (const std::string_view name : names) {
        for (const std::string_view suffix : {".png", "_dark.png"}) {
            const std::string path = "romfs/icons/control_" + std::string(name) +
                                     std::string(suffix);
            SCOPED_TRACE(path);
            SDL_Surface* image = IMG_Load(path.c_str());
            ASSERT_NE(image, nullptr) << IMG_GetError();
            EXPECT_EQ(image->w, 32);
            EXPECT_EQ(image->h, 32);
            SDL_FreeSurface(image);
        }
    }
}

TEST(UiCache, StageHeadingsAcceptBorrowedViews) {
    static_assert(std::is_same_v<decltype(&quickrop::StageView::panel),
                                 SDL_Rect (quickrop::StageView::*)(const SDL_Rect&,
                                                                   std::string_view)>);
}

TEST(UiCache, TextAcceptsBorrowedView) {
    static_assert(std::is_invocable_v<decltype(&quickrop::ui::Renderer::text),
                                      quickrop::ui::Renderer&, int, int, std::string_view,
                                      int, quickrop::ui::Color, quickrop::ui::Align, bool, bool>);
}

TEST(UiCache, ThemeSelectsPaletteByValue) {
    quickrop::ui::Renderer renderer;
    EXPECT_FALSE(renderer.colors().dark);
    renderer.set_dark(true);
    EXPECT_TRUE(renderer.colors().dark);
    renderer.set_dark(false);
    EXPECT_FALSE(renderer.colors().dark);
}

TEST(UiCache, RendererTeardownAndReinitialization) {
    ASSERT_EQ(SDL_setenv("SDL_VIDEODRIVER", "dummy", 1), 0);
    ASSERT_EQ(SDL_setenv("SDL_RENDER_DRIVER", "software", 1), 0);
    quickrop::ui::Renderer renderer;
    ASSERT_TRUE(renderer.init()) << SDL_GetError();
    const auto color = quickrop::ui::RGB(40, 40, 40);
    renderer.fill_rounded({0, 0, 32, 32}, color, 8);
    renderer.stroke_rounded({40, 0, 32, 32}, color, 8);
    const SDL_Rect clip{0, 0, 128, 128};
    renderer.clip(clip);
    renderer.clear_clip();
    renderer.image("romfs/icons/logo.png", 80, 16, 24);
    renderer.shutdown();
    renderer.shutdown();
    EXPECT_EQ(SDL_WasInit(SDL_INIT_VIDEO), 0u);
    ASSERT_TRUE(renderer.init()) << SDL_GetError();
    renderer.shutdown();
    EXPECT_EQ(SDL_WasInit(SDL_INIT_VIDEO), 0u);
}
