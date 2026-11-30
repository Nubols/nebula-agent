#pragma once
#include <string>

struct WorkItem {
    std::string hook_name;     // named hook — used to find claiming sessions (may be "")
    bool fire_default;         // also fire in the default (TUI) session
    std::string prompt;        // rendered prompt text
    std::string source;        // human-readable event label, e.g. "webhook:/webhook/github"
    std::string definition_id; // revalidated before dispatch after reload
    std::string target_chat;   // direct internal event target; bypasses hook routing
    bool user_message = false; // a message the user queued while the chat was busy
    std::string queue_id;      // its id in the chat's visible queue
};
