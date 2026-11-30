#pragma once

#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class TaskSupervisor {
public:
    static TaskSupervisor& instance();
    ~TaskSupervisor();

    bool start(const std::string& label, std::function<void()> fn);
    void reap_completed();
    size_t active_count();
    // Stop admission and join every owned worker. wait_budget is the grace
    // period before warning; returns the number that exceeded that grace.
    // It never detaches workers or abandons their captured state.
    size_t shutdown(std::chrono::milliseconds wait_budget);

private:
    struct Task {
        std::string label;
        std::thread thread;
        std::exception_ptr failure;
        std::atomic<bool> done{false};
    };

    std::mutex mtx_;
    bool stopping_ = false;
    std::vector<std::shared_ptr<Task>> tasks_;
};
