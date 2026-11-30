#include "runtime/execution/task_supervisor.hpp"
#include "runtime/execution/background_events.hpp"

#include <algorithm>
#include <exception>
#include <memory>

TaskSupervisor& TaskSupervisor::instance() {
    static TaskSupervisor supervisor;
    return supervisor;
}

TaskSupervisor::~TaskSupervisor() {
    shutdown(std::chrono::milliseconds(0));
}

bool TaskSupervisor::start(const std::string& label, std::function<void()> fn) {
    reap_completed();

    auto task = std::make_shared<Task>();
    task->label = label;

    std::lock_guard<std::mutex> lock(mtx_);
    if (stopping_)
        return false;
    task->thread = std::thread([task, fn = std::move(fn)]() mutable {
        try {
            fn();
        } catch (...) {
            task->failure = std::current_exception();
        }
        task->done.store(true, std::memory_order_release);
    });
    tasks_.push_back(task);
    return true;
}

void TaskSupervisor::reap_completed() {
    std::vector<std::shared_ptr<Task>> done;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = tasks_.begin();
        while (it != tasks_.end()) {
            if ((*it)->done.load(std::memory_order_acquire)) {
                done.push_back(*it);
                it = tasks_.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (auto& task : done) {
        if (task->thread.joinable())
            task->thread.join();
        if (!task->failure)
            continue;
        try {
            std::rethrow_exception(task->failure);
        } catch (const std::exception& error) {
            emit_diagnostic({{"source", "task:" + task->label}, {"severity", "error"}, {"message", error.what()}});
        } catch (...) {
            emit_diagnostic({{"source", "task:" + task->label}, {"severity", "error"}, {"message", "unknown exception"}});
        }
    }
}

size_t TaskSupervisor::active_count() {
    reap_completed();
    std::lock_guard<std::mutex> lock(mtx_);
    return tasks_.size();
}

size_t TaskSupervisor::shutdown(std::chrono::milliseconds wait_budget) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        stopping_ = true;
    }

    auto deadline = std::chrono::steady_clock::now() + wait_budget;
    while (std::chrono::steady_clock::now() < deadline) {
        reap_completed();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (tasks_.empty())
                return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    std::vector<std::shared_ptr<Task>> remaining;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        remaining.swap(tasks_);
    }
    if (!remaining.empty())
        emit_diagnostic({{"source", "runtime.shutdown"},
                         {"severity", "warning"},
                         {"message", "Shutdown grace exceeded; joining " + std::to_string(remaining.size()) + " owned workers"}});
    for (auto& task : remaining) {
        if (task->thread.joinable())
            task->thread.join();
        if (task->failure) {
            try {
                std::rethrow_exception(task->failure);
            } catch (const std::exception& error) {
                emit_diagnostic({{"source", "task:" + task->label}, {"severity", "error"}, {"message", error.what()}});
            } catch (...) {
                emit_diagnostic({{"source", "task:" + task->label}, {"severity", "error"}, {"message", "unknown exception"}});
            }
        }
    }
    return remaining.size();
}
