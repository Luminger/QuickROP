#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace quickrop::delivery {

inline constexpr std::size_t kDeliveryDataSize = 0xe0;
inline constexpr std::size_t kDeliveryKeySize = 32;

inline void clear_secret(void* data, std::size_t size) {
    auto* bytes = static_cast<volatile std::uint8_t*>(data);
    for (std::size_t index = 0; index < size; ++index) bytes[index] = 0;
}

struct SigningMaterial {
    std::array<std::uint8_t, kDeliveryKeySize> system_key{};
    std::array<std::uint8_t, kDeliveryKeySize> application_key{};
    std::array<std::uint8_t, 256> system_source{};
    bool ready = false;

    SigningMaterial() = default;
    SigningMaterial(const SigningMaterial&) = delete;
    SigningMaterial& operator=(const SigningMaterial&) = delete;
    ~SigningMaterial() { clear(); }

    void clear() {
        clear_secret(system_key.data(), system_key.size());
        clear_secret(application_key.data(), application_key.size());
        system_source.fill(0);
        ready = false;
    }
};

enum class KeyScanResult {
    Found,
    Missing,
    Ambiguous,
    Cancelled,
};

template <typename CalculateMac>
KeyScanResult find_delivery_key(std::span<const std::uint8_t> code_data,
                                std::span<const std::uint8_t, kDeliveryDataSize> record,
                                std::span<const std::uint8_t, kDeliveryKeySize> expected,
                                const std::atomic<bool>& cancel,
                                CalculateMac&& calculate_mac,
                                std::array<std::uint8_t, kDeliveryKeySize>& key) {
    clear_secret(key.data(), key.size());
    if (code_data.size() < key.size()) return KeyScanResult::Missing;
    bool found = false;
    std::array<std::uint8_t, kDeliveryKeySize> actual{};
    for (std::size_t offset = 0; offset <= code_data.size() - key.size(); ++offset) {
        if ((offset & 0x3fff) == 0 && cancel.load()) {
            clear_secret(actual.data(), actual.size());
            clear_secret(key.data(), key.size());
            return KeyScanResult::Cancelled;
        }
        calculate_mac(actual.data(), code_data.data() + offset, record.data(), record.size());
        std::uint8_t difference = 0;
        for (std::size_t index = 0; index < actual.size(); ++index) {
            difference |= actual[index] ^ expected[index];
        }
        if (difference != 0) continue;
        if (found) {
            std::uint8_t key_difference = 0;
            for (std::size_t index = 0; index < key.size(); ++index) {
                key_difference |= key[index] ^ code_data[offset + index];
            }
            if (key_difference != 0) {
                clear_secret(actual.data(), actual.size());
                clear_secret(key.data(), key.size());
                return KeyScanResult::Ambiguous;
            }
        } else {
            for (std::size_t index = 0; index < key.size(); ++index) {
                key[index] = code_data[offset + index];
            }
            found = true;
        }
    }
    clear_secret(actual.data(), actual.size());
    return found ? KeyScanResult::Found : KeyScanResult::Missing;
}

template <typename Verify>
KeyScanResult find_neighbor_application_key(
    std::span<const std::uint8_t> code_data,
    std::span<const std::uint8_t, kDeliveryKeySize> system_key,
    const std::atomic<bool>& cancel, Verify&& verify,
    std::array<std::uint8_t, kDeliveryKeySize>& application_key) {
    clear_secret(application_key.data(), application_key.size());
    if (code_data.size() < 2 * kDeliveryKeySize) return KeyScanResult::Missing;
    bool found = false;
    auto cursor = code_data.begin();
    while (cursor != code_data.end()) {
        if (cancel.load()) {
            clear_secret(application_key.data(), application_key.size());
            return KeyScanResult::Cancelled;
        }
        const auto match = std::search(cursor, code_data.end(), system_key.begin(),
                                       system_key.end());
        if (match == code_data.end()) break;
        const auto offset = static_cast<std::size_t>(match - code_data.begin());
        if (offset <= code_data.size() - 2 * kDeliveryKeySize) {
            const auto* candidate = code_data.data() + offset + kDeliveryKeySize;
            if (verify(candidate)) {
                if (found && !std::equal(application_key.begin(), application_key.end(),
                                         candidate)) {
                    clear_secret(application_key.data(), application_key.size());
                    return KeyScanResult::Ambiguous;
                }
                std::copy_n(candidate, application_key.size(), application_key.begin());
                found = true;
            }
        }
        cursor = match + 1;
    }
    return found ? KeyScanResult::Found : KeyScanResult::Missing;
}

using SigningProgress = std::function<void(const std::string&)>;

bool load_running_firmware(SigningMaterial& material, const std::atomic<bool>& cancel,
                           const SigningProgress& progress, std::string& error);

} // namespace quickrop::delivery
