#pragma once

#include "agent/runner.hpp"
#include "session/session_manager.hpp"
#include "tui/queued_input.hpp"
#include <deque>
#include <memory>
#include <string>

namespace tui {

TurnResult run_responsive_turn(const Session& session, json& messages, std::deque<QueuedInput>& queued, std::string& history_revision);
// Attach to an existing runtime run without taking ownership of its lifetime.
TurnResult watch_responsive_run(const Session& session, const std::string& run_id, json& messages, std::deque<QueuedInput>& queued,
                                std::string& history_revision);
void set_conversation_screen(bool enabled);
bool conversation_screen_enabled();
char* read_conversation_input();
void save_queued_input(const std::string& chat, const std::deque<QueuedInput>& queued);
std::deque<QueuedInput> load_queued_input(const std::string& chat);

class TurnStreamRenderer {
public:
    TurnStreamRenderer();
    ~TurnStreamRenderer();

    void thinking(const std::string& text);
    void text(const std::string& text);
    void error(const std::string& text);
    void finish(bool has_pending_tools, const std::string& assistant_text);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tui
