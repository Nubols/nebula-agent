#include "agent/subagent.hpp"
#include "config/agent_md.hpp"
#include "runtime/execution/run_service.hpp"
#include "session/session.hpp"
#include "session/session_manager.hpp"
#include "tools/registry.hpp"

static json run(const json& args, const ToolContext& context) {
    std::string name = args.value("name", "");
    std::string task = args.value("task", "");
    if (name.empty())
        return {{"error", "name is required"}};
    if (task.empty())
        return {{"error", "task is required"}};

    std::string parent = context.session_name;
    if (parent.empty())
        return {{"error", "no active parent session"}};

    SessionMeta parent_meta = load_session_meta(parent);
    if (parent_meta.kind == "subagent")
        return {{"error", "subagents are limited to one level"}};

    bool explicit_agent = args.contains("agent") && args["agent"].is_string() && !args["agent"].get<std::string>().empty();
    std::string agent_name = explicit_agent ? args.value("agent", "") : "";
    std::optional<AgentDef> agent;
    if (explicit_agent) {
        agent = load_agent_file(agent_name);
        if (!agent)
            return {{"error", "agent not found: " + agent_name}};
    } else {
        agent = inherited_subagent_agent(parent);
    }

    json messages = build_subagent_initial_messages(parent, task);
    SessionMeta meta;
    meta.kind = "subagent";
    meta.parent_chat = parent;
    meta.purpose = task;
    meta.status = "working";

    const auto settings = subagent_initial_settings(parent, meta, agent, !explicit_agent);
    const auto child = create_subagent_chat("sub-" + subagent_slugify(name, "task"), messages, settings);
    SessionManager::instance().get_or_create(child);

    bool auto_start = args.value("start", true);
    if (auto_start)
        RunService::start_subagent(child);

    return {{"ok", true},
            {"chat", child},
            {"parent", parent},
            {"agent", agent ? (agent->name.empty() ? "parent profile" : agent->name) : "default"},
            {"started", auto_start}};
}

void register_create_subagent_tool() {
    register_tool(
        {"create_subagent",
         "Create a one-level subagent for a delegated task. The subagent "
         "gets a small parent context packet, has its own chat history, and runs "
         "asynchronously without adding its full transcript to the parent. Use a "
         "short explicit name when delegating so results are easy to track.",
         {{"type", "object"},
          {"properties",
           {{"name", {{"type", "string"}, {"description", "Short human-readable child name. It will be sanitized and deduplicated."}}},
            {"task", {{"type", "string"}, {"description", "Task delegated to the subagent."}}},
            {"agent",
             {{"type", "string"},
              {"description", "Optional existing agent profile name. Omit it for a standard session with the parent's model, "
                              "effort and security mode (a parent running a named profile passes that profile on); do not "
                              "invent a profile name."}}},
            {"start", {{"type", "boolean"}, {"description", "Whether to start the subagent immediately. Defaults to true."}}}}},
          {"required", json::array({"name", "task"})}},
         run});
}
