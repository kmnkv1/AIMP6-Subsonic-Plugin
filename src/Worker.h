#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

// One background thread for everything that talks to the server, so AIMP's
// main thread never waits for the network. Jobs run in order; an optional
// tick fires when the queue has been idle for the given interval.
class Worker {
public:
    ~Worker() { Stop(); }
    void Start(std::function<void()> tick, std::chrono::seconds interval);
    void Post(std::function<void()> job);
    void Stop(); // drops queued jobs and waits for the running one

private:
    void Run();

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    std::function<void()> tick_;
    std::chrono::seconds interval_{0};
    bool stopping_{false};
};
