#include "http/agent_request.hpp"

std::optional<AgentDef> resolve_agent_from_request(const json& body, const std::string& cwd) {
    if (body.contains("agent_md") && body["agent_md"].is_string()) {
        AgentDef def = parse_agent_md(body["agent_md"].get<std::string>());
        return def;
    }
    if (body.contains("agent") && body["agent"].is_string()) {
        return load_agent_file(body["agent"].get<std::string>(), cwd);
    }
    return std::nullopt;
}
