#pragma once

#include <cstddef>

namespace quickrop::ui {

inline constexpr std::size_t kTextTextureCountMax = 256;
inline constexpr std::size_t kTextTextureBytesMax = 8 * 1024 * 1024;

constexpr bool text_cache_needs_eviction(std::size_t entries, std::size_t used_bytes,
                                         std::size_t incoming_bytes) {
    return entries >= kTextTextureCountMax ||
           used_bytes > kTextTextureBytesMax ||
           incoming_bytes > kTextTextureBytesMax - used_bytes;
}

static_assert(!text_cache_needs_eviction(0, 0, 1));
static_assert(text_cache_needs_eviction(kTextTextureCountMax, 0, 1));
static_assert(text_cache_needs_eviction(1, kTextTextureBytesMax, 1));

} // namespace quickrop::ui
