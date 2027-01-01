#include "ui.hpp"
#include "text_cache_limit.hpp"

#include <SDL_image.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace quickrop::ui {
namespace {

constexpr const char* kFontRegular = "romfs:/fonts/Roboto-Regular.ttf";
constexpr const char* kFontBold = "romfs:/fonts/Roboto-Bold.ttf";
constexpr const char* kFontMono = "romfs:/fonts/RobotoMono-Regular.ttf";

struct SurfaceDeleter {
    void operator()(SDL_Surface* surface) const {
        if (surface) SDL_FreeSurface(surface);
    }
};
using Surface = std::unique_ptr<SDL_Surface, SurfaceDeleter>;

uint32_t packed_color(Color color) {
    return (uint32_t(color.r) << 24) | (uint32_t(color.g) << 16) |
           (uint32_t(color.b) << 8) | uint32_t(color.a);
}

} // namespace

Renderer::~Renderer() {
    shutdown();
}

bool Renderer::init() {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) < 0) {
        return false;
    }
    sdl_ = true;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");

    window_.reset(SDL_CreateWindow("QuickROP", 0, 0, 1280, 720, 0));
    if (!window_) {
        return false;
    }

    renderer_.reset(SDL_CreateRenderer(
        window_.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC));
    if (!renderer_) {
        renderer_.reset(SDL_CreateRenderer(window_.get(), -1, 0));
    }
    if (!renderer_) {
        return false;
    }

    SDL_RenderSetLogicalSize(renderer_.get(), 1280, 720);
    SDL_SetRenderDrawBlendMode(renderer_.get(), SDL_BLENDMODE_BLEND);

    if (TTF_Init() < 0) {
        return false;
    }
    ttf_ = true;

    if (IMG_Init(IMG_INIT_PNG) == 0) {
        return false;
    }
    img_ = true;
    return true;
}

void Renderer::shutdown() {
    shapes_.clear();
    images_.clear();
    textures_.clear();
    text_recency_.clear();
    transient_text_ = {};
    text_bytes_ = 0;
    text_creations_ = 0;
    fonts_.clear();
    if (img_) {
        IMG_Quit();
        img_ = false;
    }
    if (ttf_) {
        TTF_Quit();
        ttf_ = false;
    }
    renderer_.reset();
    window_.reset();
    if (sdl_) {
        SDL_Quit();
        sdl_ = false;
    }
}

void Renderer::begin_frame(const Color& background) {
    SDL_SetRenderDrawColor(renderer_.get(), background.r, background.g, background.b, background.a);
    SDL_RenderClear(renderer_.get());
}

void Renderer::present() {
    SDL_RenderPresent(renderer_.get());
}

SDL_Texture* Renderer::shape_texture(const ShapeKey& key) {
    auto it = shapes_.find(key);
    if (it != shapes_.end()) {
        return it->second.get();
    }

    Surface surface{SDL_CreateRGBSurfaceWithFormat(0, key.w, key.h, 32,
                                                   SDL_PIXELFORMAT_RGBA32)};
    if (!surface) {
        return nullptr;
    }

    const float hw = static_cast<float>(key.w) * 0.5f;
    const float hh = static_cast<float>(key.h) * 0.5f;
    const float radius = std::min(static_cast<float>(key.radius), std::min(hw, hh));
    const float border = std::min(static_cast<float>(key.width), std::min(hw, hh));
    const float inner_radius = std::max(0.0f, radius - border);
    const uint8_t cr = static_cast<uint8_t>((key.color >> 24) & 0xff);
    const uint8_t cg = static_cast<uint8_t>((key.color >> 16) & 0xff);
    const uint8_t cb = static_cast<uint8_t>((key.color >> 8) & 0xff);
    const uint8_t ca = static_cast<uint8_t>(key.color & 0xff);

    const auto sdf = [](float px, float py, float hx, float hy, float r) {
        const float qx = std::fabs(px) - hx + r;
        const float qy = std::fabs(py) - hy + r;
        const float ax = std::max(qx, 0.0f);
        const float ay = std::max(qy, 0.0f);
        return std::min(std::max(qx, qy), 0.0f) + std::sqrt(ax * ax + ay * ay) - r;
    };

    auto* pixels = static_cast<Uint32*>(surface->pixels);
    const int pitch = surface->pitch / 4;
    for (int y = 0; y < key.h; ++y) {
        for (int x = 0; x < key.w; ++x) {
            const float px = static_cast<float>(x) + 0.5f - hw;
            const float py = static_cast<float>(y) + 0.5f - hh;
            float coverage = std::clamp(0.5f - sdf(px, py, hw, hh, radius), 0.0f, 1.0f);
            if (key.width > 0) {
                const float inner =
                    std::clamp(0.5f - sdf(px, py, hw - border, hh - border, inner_radius),
                               0.0f, 1.0f);
                coverage = std::max(0.0f, coverage - inner);
            }
            const uint8_t alpha =
                static_cast<uint8_t>(std::lround((ca / 255.0f) * coverage * 255.0f));
            pixels[y * pitch + x] = SDL_MapRGBA(surface->format, cr, cg, cb, alpha);
        }
    }

    Texture texture{SDL_CreateTextureFromSurface(renderer_.get(), surface.get())};
    if (!texture) {
        return nullptr;
    }
    SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND);
    SDL_Texture* result = texture.get();
    shapes_.emplace(key, std::move(texture));
    return result;
}

void Renderer::fill_rounded(const SDL_Rect& rect, Color color, int radius) {
    if (rect.w <= 0 || rect.h <= 0) return;
    if (radius <= 0) {
        SDL_SetRenderDrawColor(renderer_.get(), color.r, color.g, color.b, color.a);
        SDL_SetRenderDrawBlendMode(renderer_.get(), SDL_BLENDMODE_BLEND);
        SDL_RenderFillRect(renderer_.get(), &rect);
        return;
    }
    ShapeKey key{rect.w, rect.h, radius, 0, packed_color(color)};
    if (SDL_Texture* texture = shape_texture(key)) {
        SDL_RenderCopy(renderer_.get(), texture, nullptr, &rect);
    }
}

void Renderer::stroke_rounded(const SDL_Rect& rect, Color color, int radius, int width) {
    if (rect.w <= 0 || rect.h <= 0 || width <= 0) return;
    if (radius <= 0) {
        SDL_SetRenderDrawColor(renderer_.get(), color.r, color.g, color.b, color.a);
        SDL_SetRenderDrawBlendMode(renderer_.get(), SDL_BLENDMODE_BLEND);
        for (int i = 0; i < width; ++i) {
            SDL_Rect edge{rect.x + i, rect.y + i, rect.w - i * 2, rect.h - i * 2};
            if (edge.w > 0 && edge.h > 0) SDL_RenderDrawRect(renderer_.get(), &edge);
        }
        return;
    }
    ShapeKey key{rect.w, rect.h, radius, width, packed_color(color)};
    if (SDL_Texture* texture = shape_texture(key)) {
        SDL_RenderCopy(renderer_.get(), texture, nullptr, &rect);
    }
}

TTF_Font* Renderer::font(int size, bool bold, bool mono) {
    FontKey key{size, bold, mono};
    auto it = fonts_.find(key);
    if (it != fonts_.end()) {
        return it->second.get();
    }
    const char* path = mono ? kFontMono : bold ? kFontBold : kFontRegular;
    TTF_Font* font = TTF_OpenFont(path, size);
    if (!font) {
        return nullptr;
    }
    TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
    fonts_.emplace(key, std::unique_ptr<TTF_Font, FontDeleter>{font});
    return font;
}

int Renderer::font_height(int size, bool bold, bool mono) {
    TTF_Font* f = font(size, bold, mono);
    return f ? TTF_FontHeight(f) : size;
}

int Renderer::font_ascent(int size, bool bold, bool mono) {
    TTF_Font* f = font(size, bold, mono);
    return f ? TTF_FontAscent(f) : size;
}

int Renderer::text_width(const std::string& value, int size, bool bold, bool mono) {
    TTF_Font* f = font(size, bold, mono);
    if (!f) return 0;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(f, value.c_str(), &w, &h) < 0) {
        return 0;
    }
    return w;
}

Renderer::TextureEntry* Renderer::text_texture(std::string_view value, int size,
                                               Color color, bool bold, bool mono) {
    transient_text_ = {};
    TextKey key{std::string(value), size, packed_color(color), bold, mono};
    auto it = textures_.find(key);
    if (it != textures_.end()) {
        text_recency_.splice(text_recency_.end(), text_recency_, it->second.recency);
        return &it->second;
    }
    TTF_Font* f = font(size, bold, mono);
    if (!f) return nullptr;
    SDL_Color sdl_color{color.r, color.g, color.b, color.a};
    Surface surface{TTF_RenderUTF8_Blended(f, key.value.c_str(), sdl_color)};
    if (!surface) return nullptr;
    TextureEntry entry;
    entry.width = surface->w;
    entry.height = surface->h;
    const std::size_t width = static_cast<std::size_t>(entry.width);
    const std::size_t height = static_cast<std::size_t>(entry.height);
    entry.bytes = width == 0 || height == 0 || width > kTextTextureBytesMax / 4 ||
                  height > kTextTextureBytesMax / (width * 4) ?
                  kTextTextureBytesMax + 1 : width * height * 4;
    entry.texture.reset(SDL_CreateTextureFromSurface(renderer_.get(), surface.get()));
    if (!entry.texture) return nullptr;
    ++text_creations_;
    if (entry.bytes > kTextTextureBytesMax) {
        transient_text_ = std::move(entry);
        return &transient_text_;
    }
    while (text_cache_needs_eviction(textures_.size(), text_bytes_, entry.bytes)) {
        const TextKey& oldest = text_recency_.front();
        auto victim = textures_.find(oldest);
        text_bytes_ -= victim->second.bytes;
        textures_.erase(victim);
        text_recency_.pop_front();
    }
    text_recency_.push_back(key);
    entry.recency = std::prev(text_recency_.end());
    text_bytes_ += entry.bytes;
    auto [inserted, _] = textures_.emplace(std::move(key), std::move(entry));
    return &inserted->second;
}

SDL_Texture* Renderer::image_texture(const std::string& path) {
    auto it = images_.find(path);
    if (it != images_.end()) return it->second.get();
    Texture texture{IMG_LoadTexture(renderer_.get(), path.c_str())};
    if (!texture) return nullptr;
    SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
    SDL_SetTextureScaleMode(texture.get(), SDL_ScaleModeLinear);
#endif
    SDL_Texture* result = texture.get();
    images_.emplace(path, std::move(texture));
    return result;
}

void Renderer::image(const std::string& path, int cx, int cy, int size, double angle) {
    SDL_Texture* texture = image_texture(path);
    if (!texture) return;
    SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
    SDL_RenderCopyEx(renderer_.get(), texture, nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
}

void Renderer::text(int x, int y, std::string_view value, int size, Color color,
                    Align align, bool bold, bool mono) {
    if (value.empty()) return;
    TextureEntry* entry = text_texture(value, size, color, bold, mono);
    if (!entry || !entry->texture) return;
    int draw_x = x;
    if (align == Align::Center) {
        draw_x -= entry->width / 2;
    } else if (align == Align::Right) {
        draw_x -= entry->width;
    }
    SDL_Rect dst{draw_x, y, entry->width, entry->height};
    SDL_RenderCopy(renderer_.get(), entry->texture.get(), nullptr, &dst);
}

void Renderer::text_wrapped(int x, int y, int width, const std::string& value, int size,
                            Color color, int line_gap, bool bold, bool mono) {
    if (width <= 0 || value.empty()) return;
    size_t start = 0;
    int line_y = y;
    while (start <= value.size()) {
        size_t newline = value.find('\n', start);
        std::string paragraph = value.substr(start, newline == std::string::npos
                                                        ? std::string::npos
                                                        : newline - start);
        if (paragraph.empty()) {
            line_y += font_height(size, bold, mono) + line_gap;
        } else {
            size_t pos = 0;
            while (pos < paragraph.size()) {
                size_t end = paragraph.size();
                while (end > pos) {
                    std::string candidate = paragraph.substr(pos, end - pos);
                    if (text_width(candidate, size, bold, mono) <= width) {
                        break;
                    }
                    size_t space = paragraph.rfind(' ', end - 1);
                    if (space == std::string::npos || space < pos) {
                        end = pos + 1;
                        while (end < paragraph.size() &&
                               text_width(paragraph.substr(pos, end - pos + 1), size, bold, mono) <= width) {
                            ++end;
                        }
                        break;
                    }
                    end = space;
                }
                std::string line = paragraph.substr(pos, end - pos);
                text(x, line_y, line, size, color, Align::Left, bold, mono);
                line_y += font_height(size, bold, mono) + line_gap;
                pos = end;
                while (pos < paragraph.size() && paragraph[pos] == ' ') {
                    ++pos;
                }
            }
        }
        if (newline == std::string::npos) break;
        start = newline + 1;
    }
}

void Renderer::clip(const SDL_Rect& rect) {
    SDL_RenderSetClipRect(renderer_.get(), &rect);
}

void Renderer::clear_clip() {
    SDL_RenderSetClipRect(renderer_.get(), nullptr);
}

} // namespace quickrop::ui
