#include "runtime/execution/background_events.hpp"
#include "runtime/execution/task_supervisor.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

void require(bool condition, const std::string& message) {
    if (condition)
        return;
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

} // namespace

int main() {
    json diagnostics = json::array();
    set_diagnostic_sink([&](const json& event) {
        diagnostics.push_back(event);
    });
    TaskSupervisor supervisor;
    std::atomic<int> completed{0};

    require(supervisor.start("success",
                             [&completed] {
                                 ++completed;
                             }),
            "supervisor accepts a normal task");
    require(supervisor.start("failure",
                             [] {
                                 throw std::runtime_error("expected test failure");
                             }),
            "supervisor accepts a throwing task");

    for (int i = 0; i < 100 && supervisor.active_count() != 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    require(supervisor.active_count() == 0, "completed and failed tasks are reaped");
    require(completed.load() == 1, "normal task completed exactly once");
    require(diagnostics.size() == 1 && diagnostics[0].at("type") == "diagnostic" && diagnostics[0].at("source") == "task:failure" &&
                diagnostics[0].at("severity") == "error" && diagnostics[0].at("message") == "expected test failure",
            "reaped failure emits structured diagnostics exactly once");

    std::atomic<bool> joined_finished{false};
    require(supervisor.start("slow-owned",
                             [&joined_finished] {
                                 std::this_thread::sleep_for(std::chrono::milliseconds(20));
                                 joined_finished.store(true);
                             }),
            "supervisor accepts task before shutdown");
    require(supervisor.shutdown(std::chrono::milliseconds(0)) == 1, "zero-grace shutdown reports a late worker");
    require(!supervisor.start("too-late", [] {}), "supervisor rejects tasks after shutdown starts");

    require(supervisor.active_count() == 0, "shutdown drains all owned workers");
    require(joined_finished.load(), "late worker is joined before shutdown returns");

    set_diagnostic_sink({});
    std::cout << "PASS: task supervisor lifecycle\n";
    return 0;
}
