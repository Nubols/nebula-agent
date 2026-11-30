#pragma once
#include "json.hpp"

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

    std::string request_content() const {
        if (!steer)
            return text;
        return "The user interrupted the previous response to add guidance. They may want "
               "to continue the previous request, change direction, or start a new task. "
               "Read their message in the context of the interrupted conversation and follow "
               "their intent; do not automatically continue the previous request.\n\n"
               "The user has something to say:\n" +
               text;
    }
};
} // namespace tui
