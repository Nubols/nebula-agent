#pragma once

#include "json.hpp"
#include "remote/event_source.hpp"
#include "remote/model_catalog.hpp"
#include <atomic>
#include <memory>
#include <string>

std::unique_ptr<EventSource> make_claude_cli_source(const nlohmann::json& request, const std::string& model,
                                                    std::atomic<bool>* stop_flag);

nlohmann::json claude_cli_status();
// The Claude Code CLI path (NUBOLS_CLAUDE_CODE, PATH, ~/.local/bin), or "" when absent.
std::string claude_cli_executable();
// Drops the cached sign-in check, e.g. after running claude auth login.
void claude_cli_forget_status();
std::vector<RuntimeModelInfo> claude_cli_models(const nlohmann::json& status);
nlohmann::json claude_cli_usage_windows();
