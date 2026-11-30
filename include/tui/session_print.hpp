#pragma once
#include "config/agent_md.hpp"
#include "config/hooks.hpp"
#include "json.hpp"
#include <cstddef>
#include <optional>
#include <string>

void print_banner();

// Prints the unified session config block:
//   info line (chat · model · port)  — serve mode: model+port only
//   [mcp] lines with tool counts
//   [hook] lines relevant to the session  — serve mode: omitted
void print_session_info(const std::string& chat_name, std::size_t msg_count, int api_port, const std::optional<AgentDef>& agent,
                        const HooksConfig& hooks_cfg, bool serve_mode = false);

void print_resume_context(const std::string& chat, const nlohmann::json& messages);
