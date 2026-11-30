#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <vector>

// The runtime owns turn-scoped approval; adapters only present the options.
inline const std::vector<std::string>& turn_approval_options() {
    static const std::vector<std::string> options{"Yes", "Yes, and auto-accept for this turn", "No"};
    return options;
}
inline bool accept_turn_approval(int choice, const std::shared_ptr<std::atomic<bool>>& auto_accept) {
    if (choice == 1 && auto_accept)
        auto_accept->store(true);
    return choice == 0 || choice == 1;
}
