#pragma once
#include <memory>
#include <string>
#include <vector>
namespace tui {
struct TerminalSnapshot {
    std::string history, earlier, visible;
};
// Observes normal-screen output only. Live frames never enter this history.
class TerminalCapture {
    struct Impl;
    std::unique_ptr<Impl> impl_;

public:
    TerminalCapture();
    ~TerminalCapture();
};
// Render a bounded raw terminal replay through the same VT capture as history.
std::string capture_terminal_history(const std::string& raw);
void observe_terminal_output(const char* text, size_t size);
void pause_terminal_capture(bool paused);
TerminalSnapshot terminal_snapshot();
void align_terminal_cursor(int row);
void set_earlier_terminal_history(std::string text);
} // namespace tui
