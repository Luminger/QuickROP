#include "update_package.hpp"
#include "owned_fd.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace quickrop::update {
namespace {

constexpr bool valid_manifest(const PackageSpec& spec) {
    if (!spec.ticket.size || spec.ticket.size > spec.file_size ||
        spec.ticket.offset > spec.file_size - spec.ticket.size ||
        !spec.certificate.size || spec.certificate.size > spec.file_size ||
        spec.certificate.offset > spec.file_size - spec.certificate.size) return false;
    u64 total = 0;
    for (const auto& entry : spec.content) {
        if (!entry.size || entry.size > spec.file_size ||
            entry.offset > spec.file_size - entry.size) return false;
        total += entry.size;
    }
    return total == spec.total_size;
}

static_assert(valid_manifest(kPackages[0]));
static_assert(valid_manifest(kPackages[1]));

std::string result_hex(Result result) {
    char text[24]{};
    std::snprintf(text, sizeof(text), "0x%08X", result);
    return text;
}

int hex_digit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    return -1;
}

bool decode_hex(std::string_view hex, u8* output, size_t size) {
    if (hex.size() != size * 2) return false;
    for (size_t i = 0; i < size; ++i) {
        const int hi = hex_digit(hex[i * 2]);
        const int lo = hex_digit(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        output[i] = static_cast<u8>((hi << 4) | lo);
    }
    return true;
}

bool verified_file(const std::string& path, const PackageSpec& spec,
                   const FileIdentity& verified_identity, std::string& error) {
    OwnedFd file{open(path.c_str(), O_RDONLY)};
    if (!file) {
        error = "Could not open update NSP. Return to checklist and recheck the SD card.";
        return false;
    }
    struct stat status{};
    if (verified_identity.size != spec.file_size ||
        fstat(file.get(), &status) != 0 || !S_ISREG(status.st_mode) ||
        !same_verified_file(verified_identity, identity_of(status))) {
        error = "Update NSP changed since SHA-1 verification. Recheck the SD card.";
        return false;
    }
    return true;
}

bool index_verified_package(const std::string& path, const PackageSpec& spec,
                            const FileIdentity& verified_identity, Package& package) {
    Package result;
    result.path = path;
    result.version = spec.version;
    result.verified_identity = verified_identity;
    result.application_version = spec.application_version;
    result.required_system = spec.required_system;
    result.total_size = spec.total_size;
    result.ticket = spec.ticket;
    result.certificate = spec.certificate;
    if (result.ticket.size > spec.file_size ||
        result.ticket.offset > spec.file_size - result.ticket.size ||
        result.certificate.size > spec.file_size ||
        result.certificate.offset > spec.file_size - result.certificate.size) return false;
    constexpr u64 kPatchId = 0x0100D71004694800ULL;
    std::memcpy(result.meta_key.data(), &kPatchId, sizeof(kPatchId));
    std::memcpy(result.meta_key.data() + 8, &spec.application_version, sizeof(u32));
    result.meta_key[12] = 0x81;
    if (!decode_hex(spec.meta_digest, result.meta_info.data(), 32)) return false;
    std::memcpy(result.meta_info.data() + 32, result.meta_info.data(), 16);
    const u32 meta_size = static_cast<u32>(spec.content[0].size);
    std::memcpy(result.meta_info.data() + 48, &meta_size, sizeof(meta_size));
    for (size_t i = 0; i < result.content.size(); ++i) {
        if (!decode_hex(spec.content[i].id, result.content[i].id.data(), 16)) return false;
        result.content[i].offset = spec.content[i].offset;
        result.content[i].size = spec.content[i].size;
        if (result.content[i].size > spec.file_size ||
            result.content[i].offset > spec.file_size - result.content[i].size) return false;
    }
    package = std::move(result);
    return true;
}

} // namespace

bool MappedNspProbe::open(const std::string& path, uint64_t expected_size,
                          std::string& error) {
    if (file_ || expected_size == 0) {
        error = "Mapped NSP probe was already opened or has no expected size.";
        return false;
    }
    char translated[FS_MAX_PATH]{};
    FsFileSystem* filesystem = nullptr;
    if (fsdevTranslatePath(path.c_str(), &filesystem, translated) != 0 || !filesystem) {
        error = "Could not resolve the NSP path on the SD card.";
        return false;
    }
    FsFile handle{};
    const Result open_result = fsFsOpenFile(filesystem, translated, FsOpenMode_Read, &handle);
    if (R_FAILED(open_result)) {
        error = "Could not open the NSP for a mapping check (" + result_hex(open_result) + ").";
        return false;
    }
    file_.emplace(handle);
    s64 actual_size = 0;
    const Result size_result = fsFileGetSize(file_->get(), &actual_size);
    if (R_FAILED(size_result) || actual_size < 0 ||
        static_cast<uint64_t>(actual_size) != expected_size) {
        file_.reset();
        error = "NSP size changed before the mapping check.";
        return false;
    }
    size_ = expected_size;
    return true;
}

bool MappedNspProbe::check(uint64_t offset, std::span<u8> buffer, std::string& error) {
    // This checks the actual POSIX read buffer, not a second hash source.
    // A later transient mapping failure is still possible.
    if (!file_ || buffer.empty() || buffer.size() > 1024 * 1024 ||
        (reinterpret_cast<uintptr_t>(buffer.data()) & 0xfff) != 0 ||
        offset > size_ || buffer.size() > size_ - offset) {
        error = "NSP mapping check has an unaligned buffer or exceeds file bounds.";
        return false;
    }
    u64 read_bytes = 0;
    const Result rc = fsFileRead(file_->get(), static_cast<s64>(offset), buffer.data(), buffer.size(),
                                 FsReadOption_None, &read_bytes);
    if (R_FAILED(rc)) {
        error = R_VALUE(rc) == 0xD401 ?
            "Filesystem rejected the page-aligned NSP buffer (" + result_hex(rc) + ")." :
            "NSP mapping check failed (" + result_hex(rc) + ").";
        return false;
    }
    if (read_bytes == 0 || read_bytes > buffer.size()) {
        error = "NSP mapping check ended before the verified file boundary.";
        return false;
    }
    return true;
}

bool open_package(const std::string& path, const std::string& version,
                  const FileIdentity& verified_identity, Package& package, std::string& error) {
    error.clear();
    for (const auto& spec : kPackages) {
        if (version != spec.version) continue;
        if (!verified_file(path, spec, verified_identity, error)) return false;
        if (index_verified_package(path, spec, verified_identity, package)) return true;
        error = "Pinned NSP metadata is inconsistent with its file size.";
        return false;
    }
    error = "This Minecraft update version is not supported. Select a pinned NSP.";
    return false;
}

bool unchanged_file(const Package& package, int fd) {
    if (fd < 0) return false;
    struct stat status{};
    return fstat(fd, &status) == 0 && S_ISREG(status.st_mode) &&
           same_verified_file(package.verified_identity, identity_of(status));
}

std::optional<size_t> find_content_index(const Package& package, std::span<const u8, 16> id) {
    for (size_t i = 0; i < package.content.size(); ++i) {
        const auto& content = package.content[i];
        if (std::equal(content.id.begin(), content.id.end(), id.begin())) return i;
    }
    return std::nullopt;
}

} // namespace quickrop::update
