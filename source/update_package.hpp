#pragma once

#include "checklist.hpp"
#include "nsp_catalog.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include <switch.h>

namespace quickrop::update {

struct Content {
    std::array<u8, 16> id{};
    EntryKind kind = EntryKind::Nca;
    u64 offset = 0;
    u64 stored_size = 0;
    u64 size = 0;
    std::array<u8, 32> sha256{};
};

struct FileExtent {
    u64 offset = 0;
    u64 size = 0;
};

struct Package {
    std::string path;
    std::string version;
    FileIdentity verified_identity;
    u32 application_version = 0;
    u32 required_system = 0;
    u64 total_size = 0;
    std::array<u8, 16> meta_key{};
    std::array<u8, 56> meta_info{};
    std::array<Content, 5> content{};
    FileExtent ticket{};
    FileExtent certificate{};
};

class MappedNspProbe {
public:
    MappedNspProbe() = default;
    MappedNspProbe(const MappedNspProbe&) = delete;
    MappedNspProbe& operator=(const MappedNspProbe&) = delete;

    bool open(const std::string& path, uint64_t expected_size, std::string& error);
    bool check(uint64_t offset, std::span<u8> buffer, std::string& error);

private:
    class OpenFsFile {
    public:
        explicit OpenFsFile(FsFile file) : handle_(file) {}
        ~OpenFsFile() { fsFileClose(&handle_); }
        OpenFsFile(const OpenFsFile&) = delete;
        OpenFsFile& operator=(const OpenFsFile&) = delete;
        FsFile* get() noexcept { return &handle_; }

    private:
        FsFile handle_;
    };

    std::optional<OpenFsFile> file_;
    uint64_t size_ = 0;
};

bool open_package(const std::string& path, const std::string& version,
                  const FileIdentity& verified_identity, Package& package, std::string& error);
bool unchanged_file(const Package& package, int fd);
std::optional<size_t> find_content_index(const Package& package, std::span<const u8, 16> id);

} // namespace quickrop::update
