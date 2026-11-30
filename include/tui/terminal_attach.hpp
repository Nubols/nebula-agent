#pragma once
#include <string>
namespace tui {
// /terminal                      list the chat's terminals
// /terminal <name>               take it over until Esc twice (the agent sees what you type)
// /terminal <name> new [command] open a terminal (a shell by default) and take it over
// /terminal <name> kill          stop it
// Returns true when it took over the screen; otherwise it printed a message.
bool terminal_command(const std::string& chat, const std::string& args);
} // namespace tui
