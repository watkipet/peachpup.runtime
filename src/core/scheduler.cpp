// SPDX-License-Identifier: Apache-2.0
#include "scheduler.hpp"

#include <algorithm>
#include <condition_variable>
#include <latch>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace peachpup::runtime::detail {
namespace {

thread_local bool scheduler_thread = false;

class Scheduler {
public:
    ~Scheduler() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        workers_.clear();
    }

    void dispatch(std::size_t count, const std::function<void()>& work) {
        auto complete = std::make_shared<std::latch>(static_cast<std::ptrdiff_t>(count));
        std::list<std::function<void()>> tasks;
        for (std::size_t i = 0; i < count; ++i) {
            tasks.emplace_back([&work, complete] {
                work();
                complete->count_down();
            });
        }
        {
            std::lock_guard lock(mutex_);
            while (workers_.size() < count) {
                workers_.emplace_back([this] { run(); });
            }
            pending_.splice(pending_.end(), tasks);
        }
        ready_.notify_all();
        complete->wait();
    }

private:
    void run() {
        scheduler_thread = true;
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [&] { return stopping_ || !pending_.empty(); });
                if (pending_.empty()) {
                    return;
                }
                task = std::move(pending_.front());
                pending_.pop_front();
            }
            task();
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::list<std::function<void()>> pending_;
    std::vector<std::jthread> workers_;
    bool stopping_ = false;
};

} // namespace

std::size_t worker_count(std::size_t jobs, std::size_t requested) {
    if (scheduler_thread || jobs < 2 || requested == 1) {
        return 1;
    }
    if (requested != 0) {
        return std::min(requested, jobs);
    }
    static const auto capacity = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    constexpr std::size_t jobs_per_worker = 8;
    return std::min<std::size_t>(capacity, (jobs - 1) / jobs_per_worker + 1);
}

void dispatch_workers(std::size_t count, const std::function<void()>& work) {
    static Scheduler scheduler;
    scheduler.dispatch(count, work);
}

} // namespace peachpup::runtime::detail
