#include "update_package.hpp"
#include "owned_fd.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace quickrop::update {
namespace {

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

bool read_exact(int fd, u8* output, size_t size) {
    size_t done = 0;
    while (done < size) {
        const ssize_t got = read(fd, output + done, size - done);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        done += static_cast<size_t>(got);
    }
    return true;
}

bool build_package(const std::string& path, const PackageSpec& spec,
                   const FileIdentity& verified_identity, const NspMatch& match,
                   Package& package) {
    Package result;
    result.path = path;
    result.version = spec.version;
    result.verified_identity = verified_identity;
    result.application_version = spec.application_version;
    result.required_system = spec.required_system;
    result.total_size = spec.total_size;
    constexpr u64 kPatchId = 0x0100D71004694800ULL;
    std::memcpy(result.meta_key.data(), &kPatchId, sizeof(kPatchId));
    std::memcpy(result.meta_key.data() + 8, &spec.application_version, sizeof(u32));
    result.meta_key[12] = 0x81;
    if (!decode_hex(spec.content[0].sha256, result.meta_info.data(), 32)) return false;
    std::memcpy(result.meta_info.data() + 32, result.meta_info.data(), 16);
    const u32 meta_size = static_cast<u32>(spec.content[0].size);
    std::memcpy(result.meta_info.data() + 48, &meta_size, sizeof(meta_size));
    for (size_t i = 0; i < result.content.size(); ++i) {
        result.content[i].id = {};
        if (!decode_hex(spec.content[i].id, result.content[i].id.data(), 16)) return false;
        if (!decode_hex(spec.content[i].sha256, result.content[i].sha256.data(), 32)) {
            return false;
        }
        result.content[i].kind = match.location.content[i].kind;
        result.content[i].offset = match.location.content[i].offset;
        result.content[i].stored_size = match.location.content[i].stored_size;
        result.content[i].size = spec.content[i].size;
    }
    result.ticket = {match.location.ticket.offset, spec.ticket.size};
    result.certificate = {match.location.certificate.offset, spec.certificate.size};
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
    for (size_t profile = 0; profile < kPackages.size(); ++profile) {
        const PackageSpec& spec = kPackages[profile];
        if (version != spec.version) continue;
        OwnedFd file{open(path.c_str(), O_RDONLY)};
        if (!file) {
            error = "Could not open the update container. Recheck the SD card.";
            return false;
        }
        struct stat status{};
        if (fstat(file.get(), &status) != 0 || !S_ISREG(status.st_mode) ||
            !same_verified_file(verified_identity, identity_of(status))) {
            error = "Update container changed since verification. Recheck the SD card.";
            return false;
        }
        const u64 file_size = static_cast<u64>(status.st_size);
        std::array<u8, kPfs0MetadataMax> header{};
        const size_t wanted = static_cast<size_t>(std::min<u64>(header.size(), file_size));
        if (lseek(file.get(), 0, SEEK_SET) < 0 || !read_exact(file.get(), header.data(), wanted)) {
            error = "Could not read the update container metadata.";
            return false;
        }
        const NspInspection inspection = identify_nsp({header.data(), wanted}, file_size);
        for (const NspMatch& match : inspection.matches) {
            if (match.profile != profile) continue;
            if (!build_package(path, spec, verified_identity, match, package)) {
                error = "Pinned update metadata could not be decoded.";
                return false;
            }
            return true;
        }
        error = "Update container does not hold the verified Minecraft " +
                std::string(spec.version) + " content.";
        return false;
    }
    error = "This Minecraft update version is not supported. Select a pinned update.";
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
