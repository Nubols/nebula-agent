#include "config/agent_md.hpp"
#include "runtime/configuration/configuration.hpp"
#include "runtime/execution/run_context.hpp"
#include "session/session.hpp"
#include "session/session_manager.hpp"
#include "tools/registry.hpp"

static json run(const json& args, const ToolContext& context) {
    std::string agent_name = args.value("agent", "");
    std::string agent_md = args.value("agent_md", "");

    const std::string& session_name = context.session_name;
    if (session_name.empty())
        return {{"error", "no active session"}};

    AgentDef def;
    bool loaded = false;

    if (!agent_name.empty()) {
        const auto result = nebula::runtime::configure_session(session_name, {{"agent", agent_name}});
        if (result.contains("error"))
            return result;
        return {{"ok", true}, {"agent", agent_name}};
    } else if (!agent_md.empty()) {
        def = parse_agent_md(agent_md);
        loaded = true;
    }

    if (!loaded)
        return {{"error", "provide 'agent' (name) or 'agent_md' (raw markdown)"}};

    std::string label = def.name.empty() ? "(inline)" : def.name;
    SessionManager::instance().set_agent(session_name, std::move(def));
    save_session_agent(session_name, "", agent_md);
    return {{"ok", true}, {"agent", label}};
}

void register_set_agent_tool() {
    Tool tool{"set_agent",
              "Set or change the agent configuration for the current session. "
              "Provide either 'agent' (name of a .nebula/agents/<name>.md file) "
              "or 'agent_md' (raw markdown string with YAML frontmatter).",
              {{"type", "object"},
               {"properties",
                {{"agent", {{"type", "string"}, {"description", "Name of an agent from .nebula/agents/"}}},
                 {"agent_md", {{"type", "string"}, {"description", "Raw agent.md markdown content"}}}}}},
              run};
    tool.default_enabled = false;
    register_tool(tool);
}
