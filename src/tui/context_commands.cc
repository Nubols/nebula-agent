#include "agent/context.hpp"
#include "session/session.hpp"
#include "tui/commands.hpp"
#include "tui/context_view.hpp"

#include <iostream>

static bool reg_context = [] {
    register_command({"context", "Show context window usage and settings", [](json& messages, const std::string&, std::string&) {
                          return run_session_command("/context", messages);
                      }});
    return true;
}();

static bool reg_compact = [] {
    register_command({"compact", "Summarize part of the chat into session memory: /compact [guidance]",
                      [](json& messages, const std::string& args, std::string&) {
                          return run_session_command("/compact" + (args.empty() ? "" : " " + args), messages);
                      }});
    return true;
}();
