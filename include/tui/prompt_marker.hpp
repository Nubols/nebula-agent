#pragma once

#include "security/security_mode.hpp"
#include "tui/colors.hpp"

#include <atomic>
#include <string>

namespace tui {

// The composer's "> " shows the active chat's security mode at a glance:
// light green in sandbox mode, light red in full (unsafe) mode, and the
// terminal's normal foreground in default mode.
inline std::atomic<SecurityMode> g_prompt_mode{SecurityMode::Default};

inline void set_prompt_mode(SecurityMode mode) {
    g_prompt_mode.store(mode, std::memory_order_relaxed);
}

inline const char* prompt_color() {
    switch (g_prompt_mode.load(std::memory_order_relaxed)) {
    case SecurityMode::Sandbox:
        return "\033[38;5;120m"; // light green
    case SecurityMode::Full:
        return "\033[38;5;210m"; // light red
    case SecurityMode::Default:
        break;
    }
    return kPrompt;
}

// "> " for linenoise and redraws; colored only when colors are enabled.
// Default mode keeps the plain marker, exactly as before.
inline std::string prompt_marker() {
    if (!color_ok() || g_prompt_mode.load(std::memory_order_relaxed) == SecurityMode::Default)
        return "> ";
    return std::string(prompt_color()) + "> " + kReset;
}

} // namespace tui
