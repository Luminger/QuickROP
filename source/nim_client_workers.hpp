#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace quickrop::nim {

class ClientWorkers {
public:
    static constexpr std::size_t kMaxActive = 4;

    ClientWorkers() = default;
    ClientWorkers(const ClientWorkers&) = delete;
    ClientWorkers& operator=(const ClientWorkers&) = delete;

    std::size_t active() {
        std::erase_if(workers_, [](const Worker& worker) {
            return worker.done->load(std::memory_order_acquire);
        });
        return workers_.size();
    }

    template <typename Task>
    bool start(Task&& task) {
        if (active() >= kMaxActive) return false;
        auto done = std::make_shared<std::atomic<bool>>(false);
        workers_.push_back({std::jthread([done, task = std::forward<Task>(task)]() mutable {
                                 task();
                                 done->store(true, std::memory_order_release);
                             }), done});
        return true;
    }

private:
    struct Worker {
        std::jthread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    std::vector<Worker> workers_;
};

} // namespace quickrop::nim
