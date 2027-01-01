#pragma once

#ifndef JSON_NOEXCEPTION
#define JSON_NOEXCEPTION
#endif

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace quickrop {

using Json = nlohmann::json;

inline Json parse_json(std::string_view text, bool& ok) {
    Json value = Json::parse(text.begin(), text.end(), nullptr, false);
    ok = !value.is_discarded();
    return value;
}

inline std::string dump_compact(const Json& value, bool ensure_ascii = false) {
    return value.dump(-1, ' ', ensure_ascii, Json::error_handler_t::replace);
}

using JsonRef = std::optional<std::reference_wrapper<const Json>>;

inline JsonRef json_field(const Json& value, std::string_view name) {
    if (!value.is_object()) return std::nullopt;
    const auto it = value.find(std::string(name));
    if (it == value.end()) return std::nullopt;
    return std::cref(*it);
}

inline JsonRef json_field(JsonRef value, std::string_view name) {
    return value ? json_field(value->get(), name) : std::nullopt;
}

inline bool json_string_equals(JsonRef value, std::string_view expected) {
    return value && value->get().is_string() &&
           value->get().get_ref<const std::string&>() == expected;
}

inline bool json_integer(JsonRef value, std::int64_t& out) {
    if (!value) return false;
    const Json& number = value->get();
    if (number.is_number_unsigned()) {
        const std::uint64_t unsigned_value = number.get<std::uint64_t>();
        if (unsigned_value >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return false;
        out = static_cast<std::int64_t>(unsigned_value);
        return true;
    }
    if (!number.is_number_integer()) return false;
    out = number.get<std::int64_t>();
    return true;
}

inline std::string json_triplet_version(JsonRef value) {
    if (!value || !value->get().is_array() || value->get().size() != 3) return {};
    const Json& parts = value->get();
    constexpr std::int64_t kVersionPartMax = 65535;
    std::array<std::int64_t, 3> version{};
    for (size_t i = 0; i < version.size(); ++i) {
        if (!json_integer(std::cref(parts[i]), version[i]) ||
            version[i] < 0 || version[i] > kVersionPartMax) return {};
    }
    return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." +
           std::to_string(version[2]);
}

} // namespace quickrop
