#pragma once

#include "firmware_signer.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <utility>
#include <vector>

namespace quickrop {

struct PrereqItem {
    std::string title;
    std::string description;
    bool ok = false;
    bool pending = false;
    std::string status;
    bool status_is_error = false;
};

struct FileIdentity {
    uint64_t device = 0;
    uint64_t inode = 0;
    uint64_t size = 0;
    int64_t modified_seconds = 0;
    long modified_nanoseconds = 0;

    bool operator==(const FileIdentity&) const = default;
};

inline FileIdentity identity_of(const struct stat& status) {
    return {static_cast<uint64_t>(status.st_dev), static_cast<uint64_t>(status.st_ino),
            static_cast<uint64_t>(status.st_size), static_cast<int64_t>(status.st_mtim.tv_sec),
            status.st_mtim.tv_nsec};
}

constexpr bool same_verified_file(const FileIdentity& expected, const FileIdentity& actual) {
    return expected.size != 0 && expected == actual;
}

static_assert(same_verified_file({1, 2, 3, 4, 5}, {1, 2, 3, 4, 5}));
static_assert(!same_verified_file({1, 2, 3, 4, 5}, {1, 3, 3, 4, 5}));
static_assert(!same_verified_file({1, 2, 3, 4, 5}, {1, 2, 3, 5, 5}));
static_assert(!same_verified_file({}, {}));

struct PayloadInfo {
    std::string name;
    std::string version;
};

struct PrereqResult {
    std::vector<PrereqItem> items;
    std::string update_11812_path;
    std::string update_12662_path;
    FileIdentity update_11812_identity;
    FileIdentity update_12662_identity;
    std::string payload_zip_path;
    std::vector<std::string> payload_zip_paths;
    std::vector<PayloadInfo> payload_zip_infos;
    bool firmware_ready = false;

    bool choose_payload_zip(const std::string& path) {
        if (items.size() < 3 || !items[2].ok ||
            std::find(payload_zip_paths.begin(), payload_zip_paths.end(), path) ==
                payload_zip_paths.end()) return false;
        payload_zip_path = path;
        return true;
    }

    bool all_ok() const {
        for (const auto& item : items) {
            if (item.pending || !item.ok) return false;
        }
        return !items.empty();
    }
};

inline std::string payload_zip_status(std::size_t valid_count) {
    if (valid_count == 0) return "No valid payload ZIP found";
    if (valid_count == 1) return "1 valid ZIP found";
    return std::to_string(valid_count) + " valid ZIPs found";
}

enum class ScanState { Pending, Passed, Failed };

struct PrereqScanUpdate {
    ScanState state;
    std::string status;
};

using ScanProgress = std::function<void(int item_index, const PrereqScanUpdate& update)>;
using ScanNotice = std::function<void(const std::string& message)>;
using ScanFound = std::function<void(int item_index, const std::string& path)>;

struct ScanEvents {
    ScanProgress progress;
    ScanNotice notice;
    ScanFound found;
};

enum class ChecklistTask { Prerequisites, Payloads };

class ChecklistWorker {
public:
    using Run = std::function<void(ChecklistTask, const std::atomic<bool>&)>;

    explicit ChecklistWorker(Run run)
        : run_(std::move(run)), worker_([this](std::stop_token stop) { loop(stop); }) {}
    ~ChecklistWorker() { stop(); }
    ChecklistWorker(const ChecklistWorker&) = delete;
    ChecklistWorker& operator=(const ChecklistWorker&) = delete;

    void request(ChecklistTask task) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cancel_.store(true);
            pending_ = task;
        }
        ready_.notify_one();
    }

    void stop() {
        if (!worker_.joinable()) return;
        cancel_.store(true);
        worker_.request_stop();
        ready_.notify_one();
        worker_.join();
    }

private:
    void loop(std::stop_token stop) {
        while (!stop.stop_requested()) {
            ChecklistTask task;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [&] { return stop.stop_requested() || pending_.has_value(); });
                if (stop.stop_requested()) return;
                task = *pending_;
                pending_.reset();
                cancel_.store(false);
            }
            run_(task, cancel_);
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::atomic<bool> cancel_{false};
    std::optional<ChecklistTask> pending_;
    Run run_;
    std::jthread worker_;
};

// A status may be "short line\nlonger explanation": the UI shows the short, direct
// first line, and the log keeps the whole thing on one line. People mispackage ZIPs
// constantly, so the message says what is wrong, not a cryptic code.
inline std::string status_ui(const std::string& status) {
    const std::size_t newline = status.find('\n');
    return newline == std::string::npos ? status : status.substr(0, newline);
}

inline std::string payload_zip_scan_status(std::size_t valid_count, const std::string& error) {
    if (valid_count == 0 && !error.empty()) return status_ui(error);
    return payload_zip_status(valid_count);
}

inline void apply_scan_update(PrereqItem& item, const PrereqScanUpdate& update) {
    item.pending = update.state == ScanState::Pending;
    item.ok = update.state == ScanState::Passed;
    item.status_is_error = update.state == ScanState::Failed;
    item.status = status_ui(update.status);
}

inline std::string status_log(const std::string& status) {
    std::string line = status;
    for (std::size_t at = line.find('\n'); at != std::string::npos; at = line.find('\n', at)) {
        line.replace(at, 1, " - ");
    }
    return line;
}

// A quick re-read of the payload ZIP folder, without re-hashing the updates, so the
// operator can drop a new pack onto the SD card and refresh the list in place.
struct PayloadScan {
    std::vector<std::string> paths;
    std::vector<PayloadInfo> infos;
    std::string selected_path;
    std::string description;
    bool ok = false;
    std::string status;
};

PayloadScan scan_payload_zips(const ScanNotice& notice = {});

PrereqResult pending_prerequisites();
PrereqResult scan_prerequisites(const ScanEvents& events, const std::atomic<bool>& cancel,
                                delivery::SigningMaterial& signer);

} // namespace quickrop
