#pragma once

#include <SDL.h>
#include <SDL_ttf.h>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace quickrop::ui {

struct Color {
    uint8_t r, g, b, a;
};

constexpr Color RGB(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return Color{r, g, b, a};
}

// Both themes use the same drawing paths; the renderer selects colors by its dark flag.
struct Palette {
    Color background;
    Color surface;
    Color border;
    Color hairline;
    Color text;
    Color muted;
    Color accent;
    Color accent_text;
    Color on_accent;
    Color focus;
    Color focus_fill;
    Color success;
    Color error;
    Color danger;
    Color danger_border;
    Color disabled;
    Color disabled_border;
    Color disabled_text;
    Color select;
    Color command;
    Color command_text;
    Color radio;
    Color track;
    Color thumb;
    Color overlay;
    bool dark;
};

constexpr Palette kLightPalette{
    .background = RGB(238, 238, 238),
    .surface = RGB(255, 255, 255),
    .border = RGB(214, 214, 214),
    .hairline = RGB(236, 236, 236),
    .text = RGB(45, 45, 45),
    .muted = RGB(110, 110, 110),
    .accent = RGB(50, 79, 241),
    .accent_text = RGB(50, 79, 241),
    .on_accent = RGB(255, 255, 255),
    .focus = RGB(13, 182, 213),
    .focus_fill = RGB(240, 244, 255),
    .success = RGB(46, 125, 50),
    .error = RGB(187, 40, 40),
    .danger = RGB(211, 47, 47),
    .danger_border = RGB(163, 32, 32),
    .disabled = RGB(207, 207, 207),
    .disabled_border = RGB(187, 187, 187),
    .disabled_text = RGB(140, 140, 140),
    .select = RGB(240, 244, 255),
    .command = RGB(232, 237, 255),
    .command_text = RGB(32, 56, 167),
    .radio = RGB(170, 176, 185),
    .track = RGB(231, 235, 241),
    .thumb = RGB(169, 181, 197),
    .overlay = RGB(0, 0, 0, 125),
    .dark = false,
};

constexpr Palette kDarkPalette{
    .background = RGB(30, 31, 34),
    .surface = RGB(43, 45, 49),
    .border = RGB(69, 72, 79),
    .hairline = RGB(58, 61, 67),
    .text = RGB(242, 242, 242),
    .muted = RGB(168, 172, 180),
    .accent = RGB(61, 90, 254),
    .accent_text = RGB(147, 165, 255),
    .on_accent = RGB(255, 255, 255),
    .focus = RGB(13, 182, 213),
    .focus_fill = RGB(44, 55, 97),
    .success = RGB(111, 207, 115),
    .error = RGB(255, 123, 123),
    .danger = RGB(211, 47, 47),
    .danger_border = RGB(111, 134, 255),
    .disabled = RGB(58, 60, 66),
    .disabled_border = RGB(69, 72, 79),
    .disabled_text = RGB(116, 120, 127),
    .select = RGB(44, 55, 97),
    .command = RGB(44, 55, 97),
    .command_text = RGB(201, 211, 255),
    .radio = RGB(125, 131, 141),
    .track = RGB(58, 61, 67),
    .thumb = RGB(107, 113, 124),
    .overlay = RGB(0, 0, 0, 150),
    .dark = true,
};

enum class Align {
    Left,
    Center,
    Right,
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init();
    void shutdown();

    void begin_frame(const Color& background);
    void present();

    void fill_rounded(const SDL_Rect& rect, Color color, int radius);
    void stroke_rounded(const SDL_Rect& rect, Color color, int radius, int width = 2);
    const Palette& colors() const noexcept { return dark_ ? kDarkPalette : kLightPalette; }
    void set_dark(bool dark) noexcept { dark_ = dark; }

    void image(const std::string& path, int cx, int cy, int size, double angle = 0.0);
    void text(int x, int y, std::string_view value, int size, Color color,
              Align align = Align::Left, bool bold = false, bool mono = false);
    void text_wrapped(int x, int y, int width, const std::string& value, int size,
                      Color color, int line_gap = 6, bool bold = false, bool mono = false);
    int text_width(const std::string& value, int size, bool bold = false, bool mono = false);
    int font_height(int size, bool bold = false, bool mono = false);
    int font_ascent(int size, bool bold = false, bool mono = false);
    std::size_t text_cache_entries() const noexcept { return textures_.size(); }
    std::size_t text_cache_bytes() const noexcept { return text_bytes_; }
    std::size_t text_texture_creations() const noexcept { return text_creations_; }
    std::size_t shape_cache_entries() const noexcept { return shapes_.size(); }
    void clip(const SDL_Rect& rect);
    void clear_clip();

private:
    struct FontKey {
        int size;
        bool bold;
        bool mono;
        bool operator<(const FontKey& other) const {
            if (size != other.size) return size < other.size;
            if (bold != other.bold) return bold < other.bold;
            return mono < other.mono;
        }
    };

    struct TextKey {
        std::string value;
        int size;
        uint32_t color;
        bool bold;
        bool mono;
        bool operator<(const TextKey& other) const {
            if (value != other.value) return value < other.value;
            if (size != other.size) return size < other.size;
            if (color != other.color) return color < other.color;
            if (bold != other.bold) return bold < other.bold;
            return mono < other.mono;
        }
    };

    struct WindowDeleter {
        void operator()(SDL_Window* window) const {
            if (window) SDL_DestroyWindow(window);
        }
    };
    struct RendererDeleter {
        void operator()(SDL_Renderer* renderer) const {
            if (renderer) SDL_DestroyRenderer(renderer);
        }
    };
    struct FontDeleter {
        void operator()(TTF_Font* font) const {
            if (font) TTF_CloseFont(font);
        }
    };
    struct TextureDeleter {
        void operator()(SDL_Texture* texture) const {
            if (texture) SDL_DestroyTexture(texture);
        }
    };
    using Texture = std::unique_ptr<SDL_Texture, TextureDeleter>;
    struct TextureEntry {
        Texture texture;
        int width = 0;
        int height = 0;
        std::size_t bytes = 0;
        std::list<TextKey>::iterator recency;
    };

    struct ShapeKey {
        int w;
        int h;
        int radius;
        int width;
        uint32_t color;
        bool operator<(const ShapeKey& other) const {
            if (w != other.w) return w < other.w;
            if (h != other.h) return h < other.h;
            if (radius != other.radius) return radius < other.radius;
            if (width != other.width) return width < other.width;
            return color < other.color;
        }
    };

    TTF_Font* font(int size, bool bold, bool mono);
    TextureEntry* text_texture(std::string_view value, int size, Color color,
                               bool bold, bool mono);
    SDL_Texture* image_texture(const std::string& path);
    SDL_Texture* shape_texture(const ShapeKey& key);

    std::unique_ptr<SDL_Window, WindowDeleter> window_;
    std::unique_ptr<SDL_Renderer, RendererDeleter> renderer_;
    std::map<FontKey, std::unique_ptr<TTF_Font, FontDeleter>> fonts_;
    std::map<TextKey, TextureEntry> textures_;
    std::list<TextKey> text_recency_;
    TextureEntry transient_text_;
    std::size_t text_bytes_ = 0;
    std::size_t text_creations_ = 0;
    bool dark_ = false;
    std::map<std::string, Texture> images_;
    std::map<ShapeKey, Texture> shapes_;
    bool ttf_ = false;
    bool img_ = false;
    bool sdl_ = false;
};

} // namespace quickrop::ui
