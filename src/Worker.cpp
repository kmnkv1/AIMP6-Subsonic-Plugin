#include "Worker.h"

#include "Diagnostics.h"

namespace {

// A job that throws is logged and dropped; the worker goes on with the next one.
void RunGuarded(const std::function<void()>& job) noexcept {
    try {
        job();
    } catch (...) {
        LogCurrentException("worker job");
    }
}

} // namespace

void Worker::Start(std::function<void()> tick, std::chrono::seconds interval) {
    tick_ = std::move(tick);
    interval_ = interval;
    thread_ = std::thread([this] { Run(); });
}

void Worker::Post(std::function<void()> job) {
    {
        std::lock_guard lock(mutex_);
        if (stopping_) {
            return;
        }
        jobs_.push_back(std::move(job));
    }
    wake_.notify_one();
}

void Worker::Stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        jobs_.clear();
    }
    wake_.notify_one();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Worker::Run() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        if (jobs_.empty()) {
            const bool woken = wake_.wait_for(lock, interval_, [this] { return stopping_ || !jobs_.empty(); });
            if (!woken && tick_) {
                lock.unlock();
                RunGuarded(tick_);
                lock.lock();
            }
            continue;
        }
        auto job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();
        RunGuarded(job);
        lock.lock();
    }
}
