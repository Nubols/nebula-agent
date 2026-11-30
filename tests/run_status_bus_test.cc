#include "runtime/execution/run_status_bus.hpp"

#include <chrono>
#include <iostream>

int main() {
    RunStatusBus& bus = RunStatusBus::instance();
    std::uint64_t cursor = bus.cursor();

    bus.publish({{"type", "run_status"}, {"action", "updated"}});
    auto event = bus.pop(cursor, std::chrono::milliseconds(100));
    if (!event || event->value("action", "") != "updated") {
        std::cerr << "FAIL: status event delivery\n";
        return 1;
    }

    auto heartbeat = bus.pop(cursor, std::chrono::milliseconds(10));
    if (heartbeat) {
        std::cerr << "FAIL: empty status bus should wait for a new event\n";
        return 1;
    }

    std::cout << "PASS: run status bus\n";
    return 0;
}
