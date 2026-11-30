#pragma once

#include "config/agent_md.hpp"
#include "json.hpp"

#include <optional>

using json = nlohmann::json;

std::optional<AgentDef> resolve_agent_from_request(const json& body, const std::string& cwd = "");
