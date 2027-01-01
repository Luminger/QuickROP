#include "firmware_signer.hpp"
#include "lcs_policy.hpp"
#include "scope_exit.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>

#include <switch.h>

namespace quickrop::delivery {
namespace {

constexpr u64 kNsProgramId = 0x010000000000001fULL;
constexpr u64 kMinecraftProgramId = 0x0100D71004694000ULL;
constexpr std::size_t kMaxCodeData = 8 * 1024 * 1024;
constexpr std::size_t kReadChunk = 0x4000;

struct SensitiveBytes {
    std::vector<u8> bytes;
    ~SensitiveBytes() { clear_secret(bytes.data(), bytes.size()); }
    SensitiveBytes(const SensitiveBytes&) = delete;
    SensitiveBytes& operator=(const SensitiveBytes&) = delete;
    SensitiveBytes() = default;
};

std::string result_hex(Result result) {
    char text[24]{};
    std::snprintf(text, sizeof(text), "0x%08X", result);
    return text;
}

bool get_system_oracle(NsSystemDeliveryInfo& system, std::string& error) {
    const Result init_rc = nsInitialize();
    if (R_FAILED(init_rc)) {
        error = "Cannot open the NS delivery service (" + result_hex(init_rc) + ").";
        return false;
    }
    ScopeExit ns_scope{[] { nsExit(); }};

    const Result system_rc = nsGetSystemDeliveryInfo(&system);
    if (R_FAILED(system_rc)) {
        error = "Cannot read signed firmware metadata (" + result_hex(system_rc) + ").";
        return false;
    }
    s32 comparison = 0;
    const Result compare_rc = nsCompareSystemDeliveryInfo(&system, &system, &comparison);
    if (R_FAILED(compare_rc)) {
        error = "NS rejected its system delivery record (" + result_hex(compare_rc) + ").";
        return false;
    }
    return true;
}

bool copy_ns_code_data(SensitiveBytes& data, const std::atomic<bool>& cancel,
                       std::string& error) {
    data.bytes.reserve(kMaxCodeData);
    if (!envIsSyscallHinted(0x60) || !envIsSyscallHinted(0x69) ||
        !envIsSyscallHinted(0x6a)) {
        error = "NS process read permissions are unavailable.";
        return false;
    }
    const Result pm_rc = pmdmntInitialize();
    if (R_FAILED(pm_rc)) {
        error = "Cannot open pm:dmnt (" + result_hex(pm_rc) + ").";
        return false;
    }
    ScopeExit pm_scope{[] { pmdmntExit(); }};

    u64 ns_pid = 0;
    const Result pid_rc = pmdmntGetProcessId(&ns_pid, kNsProgramId);
    if (R_FAILED(pid_rc) || ns_pid == 0) {
        error = "Cannot find the running NS process (" + result_hex(pid_rc) + ").";
        return false;
    }
    Handle debug = INVALID_HANDLE;
    const Result attach_rc = svcDebugActiveProcess(&debug, ns_pid);
    if (R_FAILED(attach_rc)) {
        error = "Cannot read the running NS process (" + result_hex(attach_rc) + ").";
        return false;
    }
    ScopeExit debug_scope{[debug] { svcCloseHandle(debug); }};

    u64 address = 0;
    for (int region = 0; region < 256; ++region) {
        if (cancel.load()) {
            error = "Firmware check cancelled.";
            return false;
        }
        MemoryInfo info{};
        u32 page = 0;
        const Result query_rc = svcQueryDebugProcessMemory(&info, &page, debug, address);
        if (R_FAILED(query_rc) || info.size == 0 ||
            info.addr > std::numeric_limits<u64>::max() - info.size ||
            info.addr + info.size <= address) break;
        if (info.type == MemType_CodeStatic && info.perm == Perm_R) {
            if (info.size > kMaxCodeData - data.bytes.size()) {
                error = "NS read-only code exceeds the firmware scan limit.";
                return false;
            }
            const std::size_t start = data.bytes.size();
            data.bytes.resize(start + static_cast<std::size_t>(info.size));
            for (u64 done = 0; done < info.size; done += kReadChunk) {
                const u64 length = std::min<u64>(kReadChunk, info.size - done);
                const Result read_rc = svcReadDebugProcessMemory(
                    data.bytes.data() + start + static_cast<std::size_t>(done), debug,
                    info.addr + done, length);
                if (R_FAILED(read_rc)) {
                    error = "Cannot copy NS read-only code (" + result_hex(read_rc) + ").";
                    return false;
                }
            }
        }
        address = info.addr + info.size;
    }
    if (data.bytes.size() < kDeliveryKeySize) {
        error = "NS has no readable signing-key storage.";
        return false;
    }
    return true;
}

std::string_view scan_error(KeyScanResult result) {
    switch (result) {
        case KeyScanResult::Found: return "";
        case KeyScanResult::Missing: return "The running NS signature key was not found.";
        case KeyScanResult::Ambiguous: return "The running NS signature key was ambiguous.";
        case KeyScanResult::Cancelled: return "Firmware check cancelled.";
    }
    return "The NS signature check failed.";
}

} // namespace

bool load_running_firmware(SigningMaterial& material, const std::atomic<bool>& cancel,
                           const SigningProgress& progress, std::string& error) {
    material.clear();
    error.clear();
    if (cancel.load()) return false;
    if (progress) progress("Requesting signed firmware records from NS...");
    NsSystemDeliveryInfo system{};
    if (!get_system_oracle(system, error)) return false;
    if (cancel.load()) return false;
    if (progress) progress("Copying NS read-only signing data...");
    SensitiveBytes code_data;
    if (!copy_ns_code_data(code_data, cancel, error)) return false;
    if (progress) progress("Verifying the firmware's system signing key...");
    const auto calculate_mac = [](void* out, const void* key, const void* record,
                                  std::size_t record_size) {
        hmacSha256CalculateMac(out, key, kDeliveryKeySize, record, record_size);
    };
    const auto system_bytes = std::span<const u8, kDeliveryDataSize>(
        reinterpret_cast<const u8*>(&system), kDeliveryDataSize);
    KeyScanResult result = find_delivery_key(code_data.bytes, system_bytes, system.hmac,
                                             cancel, calculate_mac, material.system_key);
    if (result != KeyScanResult::Found) {
        error = scan_error(result);
        material.clear();
        return false;
    }
    if (cancel.load()) {
        material.clear();
        return false;
    }
    if (progress) progress("Validating both signed records with NS...");
    const Result init_rc = nsInitialize();
    if (R_FAILED(init_rc)) {
        error = "Cannot reopen the NS delivery service (" + result_hex(init_rc) + ").";
        material.clear();
        return false;
    }
    ScopeExit ns_scope{[] { nsExit(); }};

    NsSystemDeliveryInfo advertised = system;
    advertised.data.system_update_version = kAdvertisedSystemVersion;
    calculate_mac(advertised.hmac, material.system_key.data(), &advertised,
                  kDeliveryDataSize);
    s32 comparison = 0;
    const Result system_rc = nsCompareSystemDeliveryInfo(&advertised, &advertised,
                                                          &comparison);
    if (R_FAILED(system_rc)) {
        error = "NS rejected the no-update firmware record (" +
                result_hex(system_rc) + ").";
        material.clear();
        return false;
    }
    const auto verify_application = [&](const u8* key) {
        NsApplicationDeliveryInfo application{};
        application.data.application_delivery_protocol_version =
            system.data.application_delivery_protocol_version;
        application.data.application_id = kMinecraftProgramId;
        application.data.application_version = 0x00360000;
        application.data.required_system_version = 0x34210000;
        application.data.attributes = 0x50000002;
        calculate_mac(application.hmac, key, &application, kDeliveryDataSize);
        return R_SUCCEEDED(nsCompareApplicationDeliveryInfo(
            &application, 1, &application, 1, &comparison));
    };
    result = find_neighbor_application_key(code_data.bytes, material.system_key, cancel,
                                           verify_application, material.application_key);
    if (result != KeyScanResult::Found ||
        material.system_key == material.application_key) {
        error = "NS could not validate the neighboring application signing key.";
        material.clear();
        return false;
    }
    std::memcpy(material.system_source.data(), &system, sizeof(system));
    material.ready = true;
    return true;
}

} // namespace quickrop::delivery
