#pragma once
#include "json.hpp"
#include <atomic>
#include <string>
struct Session;
namespace tui {
// A user-requested terminal command, separate from agent tool capture.
nlohmann::json run_terminal_shell(const std::string& command, const Session& session, std::atomic<bool>& stop);
} // namespace tui
