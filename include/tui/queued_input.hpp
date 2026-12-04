#pragma once
#include "json.hpp"
#include "runtime/harness_messages.hpp"

#include <string>

namespace tui {
// What waits to run after the current turn: a message the user typed, or a
// hook (or notice) that arrived for this chat, in arrival order.
struct QueuedInput {
    std::string text; // the message, or a one-line label for a hook
    bool steer = false;
    nlohmann::json event = nullptr; // the hook's event message; null for the user's own text

    bool is_hook() const {
        return event.is_object();
    }
    static QueuedInput hook(const nlohmann::json& message) {
        const std::string content = message.value("content", "");
        const std::string name = message.value("hook", "");
        return {"[hook] " + (name.empty() ? content.substr(0, content.find('\n')) : name), false, message};
    }

    // The harness note sent beside a steered message; empty otherwise.
    std::string harness_note() const {
        return steer ? nebula::harness::interruption_note() : std::string();
    }
};
} // namespace tui
