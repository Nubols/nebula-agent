#pragma once
#include "json.hpp"
#include <optional>
#include <string>
struct linenoiseState;
namespace tui {
// Hook and notice events for the chat open in the TUI wait here; the TUI runs
// each as its own turn, like a typed message.
std::optional<nlohmann::json> take_foreground_event(const std::string& chat);
void rename_foreground_events(const std::string& from, const std::string& to);
bool foreground_event_waiting(const std::string& chat);
// The idle prompt's callback: shows background output and ends the prompt
// (keeping the draft) when an event is waiting for the open chat.
void idle_prompt(linenoiseState* editor);
void install_background_view(bool terminal_runs);
void set_background_conversation_screen(bool enabled);
void bg_print(const std::string& message);
void flush_background_messages(linenoiseState* editor);
// True once a status line printed since the last call: the composer's blank
// row is then above that line, not right above the composer.
bool take_background_lines_printed();
void push_hook_render_suppression();
void pop_hook_render_suppression();
void flush_pending_hook_renders(const std::string& chat);
void discard_pending_hook_renders(const std::string& chat);
} // namespace tui
