#include "firmware_signer.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <iostream>
#include <vector>
#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace {

using quickrop::delivery::KeyScanResult;
using quickrop::delivery::SigningMaterial;
using quickrop::delivery::find_delivery_key;
using quickrop::delivery::find_neighbor_application_key;
using quickrop::delivery::kDeliveryDataSize;
using quickrop::delivery::kDeliveryKeySize;

const auto calculate_mac = [](void* out, const void* key, const void* data,
                              std::size_t data_size) {
    unsigned length = 0;
    HMAC(EVP_sha256(), key, kDeliveryKeySize, static_cast<const unsigned char*>(data),
         data_size, static_cast<unsigned char*>(out), &length);
};

bool finds_distinct_unaligned_keys() {
    std::array<std::uint8_t, kDeliveryDataSize> system_data{};
    std::array<std::uint8_t, kDeliveryDataSize> application_data{};
    std::array<std::uint8_t, kDeliveryKeySize> system_key{};
    std::array<std::uint8_t, kDeliveryKeySize> application_key{};
    for (std::size_t index = 0; index < system_key.size(); ++index) {
        system_key[index] = static_cast<std::uint8_t>(index + 1);
        application_key[index] = static_cast<std::uint8_t>(index + 33);
    }
    system_data[17] = 0x31;
    application_data[45] = 0x72;
    std::array<std::uint8_t, kDeliveryKeySize> system_mac{};
    std::array<std::uint8_t, kDeliveryKeySize> application_mac{};
    calculate_mac(system_mac.data(), system_key.data(), system_data.data(),
                  system_data.size());
    calculate_mac(application_mac.data(), application_key.data(), application_data.data(),
                  application_data.size());
    std::vector<std::uint8_t> code_data(701, 0x93);
    std::copy(system_key.begin(), system_key.end(), code_data.begin() + 13);
    std::copy(application_key.begin(), application_key.end(), code_data.begin() + 513);
    std::atomic<bool> cancel{false};
    std::array<std::uint8_t, kDeliveryKeySize> recovered_system{};
    std::array<std::uint8_t, kDeliveryKeySize> recovered_application{};
    if (find_delivery_key(code_data, system_data, system_mac, cancel, calculate_mac,
                          recovered_system) != KeyScanResult::Found ||
        find_delivery_key(code_data, application_data, application_mac, cancel,
                          calculate_mac, recovered_application) != KeyScanResult::Found ||
        recovered_system != system_key || recovered_application != application_key) return false;

    application_data[45] ^= 0x01;
    return find_delivery_key(code_data, application_data, application_mac, cancel,
                             calculate_mac, recovered_application) == KeyScanResult::Missing &&
           recovered_application == std::array<std::uint8_t, kDeliveryKeySize>{};
}

bool rejects_ambiguous_and_cancelled_scans() {
    std::vector<std::uint8_t> code_data(64);
    for (std::size_t index = 0; index < code_data.size(); ++index) {
        code_data[index] = static_cast<std::uint8_t>(index);
    }
    std::array<std::uint8_t, kDeliveryDataSize> record{};
    std::array<std::uint8_t, kDeliveryKeySize> expected{};
    std::array<std::uint8_t, kDeliveryKeySize> recovered{};
    const auto constant_mac = [](void* out, const void*, const void*, std::size_t) {
        std::fill_n(static_cast<std::uint8_t*>(out), kDeliveryKeySize, 0);
    };
    std::atomic<bool> cancel{false};
    if (find_delivery_key(code_data, record, expected, cancel, constant_mac, recovered) !=
            KeyScanResult::Ambiguous ||
        recovered != std::array<std::uint8_t, kDeliveryKeySize>{}) return false;
    cancel.store(true);
    return find_delivery_key(code_data, record, expected, cancel, constant_mac, recovered) ==
               KeyScanResult::Cancelled &&
           recovered == std::array<std::uint8_t, kDeliveryKeySize>{};
}

bool validates_neighboring_application_key() {
    std::array<std::uint8_t, kDeliveryKeySize> system_key{};
    std::array<std::uint8_t, kDeliveryKeySize> application_key{};
    std::array<std::uint8_t, kDeliveryKeySize> recovered{};
    for (std::size_t index = 0; index < system_key.size(); ++index) {
        system_key[index] = static_cast<std::uint8_t>(index + 1);
        application_key[index] = static_cast<std::uint8_t>(index + 33);
    }
    std::vector<std::uint8_t> code_data(147, 0x7d);
    std::copy(system_key.begin(), system_key.end(), code_data.begin() + 13);
    std::copy(application_key.begin(), application_key.end(), code_data.begin() + 45);
    std::atomic<bool> cancel{false};
    const auto verify = [&](const std::uint8_t* candidate) {
        return std::equal(application_key.begin(), application_key.end(), candidate);
    };
    if (find_neighbor_application_key(code_data, system_key, cancel, verify, recovered) !=
            KeyScanResult::Found || recovered != application_key) return false;
    code_data[45] ^= 0x01;
    if (find_neighbor_application_key(code_data, system_key, cancel, verify, recovered) !=
            KeyScanResult::Missing ||
        recovered != std::array<std::uint8_t, kDeliveryKeySize>{}) return false;
    std::vector<std::uint8_t> short_data(63, 0x7d);
    if (find_neighbor_application_key(short_data, system_key, cancel, verify, recovered) !=
            KeyScanResult::Missing) return false;
    cancel.store(true);
    return find_neighbor_application_key(code_data, system_key, cancel, verify, recovered) ==
               KeyScanResult::Cancelled &&
           recovered == std::array<std::uint8_t, kDeliveryKeySize>{};
}

bool erases_signing_material() {
    SigningMaterial material;
    material.system_key.fill(0x33);
    material.application_key.fill(0x77);
    material.system_source.fill(0x55);
    material.ready = true;
    material.clear();
    return !material.ready &&
           material.system_key == std::array<std::uint8_t, kDeliveryKeySize>{} &&
           material.application_key == std::array<std::uint8_t, kDeliveryKeySize>{} &&
           material.system_source == std::array<std::uint8_t, 256>{};
}

} // namespace

TEST(FirmwareSigner, FindsDistinctUnalignedKeys) {
    EXPECT_TRUE(finds_distinct_unaligned_keys());
}

TEST(FirmwareSigner, RejectsAmbiguousAndCancelledScans) {
    EXPECT_TRUE(rejects_ambiguous_and_cancelled_scans());
}

TEST(FirmwareSigner, ValidatesNeighboringApplicationKey) {
    EXPECT_TRUE(validates_neighboring_application_key());
}

TEST(FirmwareSigner, ErasesSigningMaterial) {
    EXPECT_TRUE(erases_signing_material());
}
