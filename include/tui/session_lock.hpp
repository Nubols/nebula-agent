#pragma once
#include "session/session.hpp"
#include <termios.h>
#include <unistd.h>

namespace tui {
// The continuous editor leaves ISIG disabled between prompts. While waiting
// for session ownership no editor consumes Ctrl+C; let the terminal deliver
// SIGINT instead, without flushing queued input. Restore before rendering.
inline ChatLock acquire_session_lock(const std::string& chat, const std::function<bool()>& stopped) {
    struct InterruptScope {
        termios saved{};
        bool changed = false;
        InterruptScope() {
            if (tcgetattr(STDIN_FILENO, &saved) != 0)
                return;
            auto waiting = saved;
            waiting.c_lflag |= ISIG | NOFLSH;
            changed = tcsetattr(STDIN_FILENO, TCSANOW, &waiting) == 0;
        }
        ~InterruptScope() {
            if (changed)
                tcsetattr(STDIN_FILENO, TCSANOW, &saved);
        }
    } interrupts;
    return ChatLock(chat, stopped);
}
} // namespace tui
