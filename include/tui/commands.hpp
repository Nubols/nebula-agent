#pragma once

#include "json.hpp"
#include <functional>
#include <string>
#include <vector>

using json = nlohmann::json;

enum class CommandResult {
    Continue, // return to the input prompt
    Exit,     // quit the REPL
    RunAgent, // messages already updated — run a full agent turn immediately
};

struct Command {
    std::string name;
    std::string description;
    std::function<CommandResult(json& messages, const std::string& args, std::string& history_revision)> fn;
    bool user_defined = false;
};

void register_command(const Command& cmd);

// Registers built-in slash commands. Call once during application startup.
void register_builtin_commands();

// Warms the /models sources (Claude Code, ChatGPT, catalog providers) on a
// short-lived background thread so the picker opens instantly. Called at
// launch and after each message; it does nothing while results are fresh.
void prefetch_models();
// Waits for a running prefetch; call once at shutdown.
void stop_model_prefetch();

// Startup picker shares the chat-list presentation and viewport.
std::string choose_continue_chat();

// Parses and dispatches a /command line.
CommandResult dispatch_command(const std::string& line, json& messages, std::string& history_revision);

// Safe navigation/inspection commands can run against a saved snapshot mid-turn.
bool command_available_while_running(const std::string& line);
CommandResult dispatch_live_command(const std::string& line, json& messages, std::string& history_revision);

// Returns a hint string for the current input buffer (used by linenoise).
std::string hint_for_input(const std::string& buf);

// Returns full-line command completions for the current input buffer.
std::vector<std::string> command_completions_for_input(const std::string& buf);

// Adapt neutral execution results to terminal presentation.
CommandResult run_session_command(const std::string& line, json& messages, bool show_output = true,
                                  std::string* history_revision = nullptr);
