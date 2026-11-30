#include "config/skills.hpp"
#include "runtime/execution/run_context.hpp"
#include "session/session_manager.hpp"
#include "tools/registry.hpp"
#include <filesystem>

#include <algorithm>

void register_load_skill_tool() {
    register_tool({"load_skill",
                   "Load a skill by name. Returns the skill's prompt so you can follow its instructions.",
                   {{"type", "object"},
                    {"properties", {{"name", {{"type", "string"}, {"description", "Skill name as listed in the system prompt"}}}}},
                    {"required", json::array({"name"})}},
                   [](const json& args, const ToolContext& context) -> json {
                       std::string name = args.value("name", "");
                       if (name.empty())
                           return {{"error", "name is required"}};

                       const auto skills = all_skills(context.working_directory);

                       // Default session (no agent): all skills allowed.
                       // Agent session without skills filter: no skills allowed.
                       // Agent session with skills filter: only listed skills allowed.
                       const std::string& session_name = context.session_name;
                       auto sess = session_name.empty() ? std::optional<Session>{} : SessionManager::instance().get(session_name);
                       bool has_agent = sess && sess->agent;
                       bool has_filter = has_agent && sess->agent->skills;
                       if (has_agent && !has_filter)
                           return {{"error", "no skills configured for this session"}};
                       if (has_filter) {
                           auto& allowed = *sess->agent->skills;
                           if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
                               return {{"error", "skill not available in this session: " + name}};
                       }

                       auto it = skills.find(name);
                       if (it == skills.end())
                           return {{"error", "skill not found: " + name}};
                       return {{"content", it->second.body},
                               {"source", it->second.source},
                               {"directory", std::filesystem::path(it->second.source).parent_path().string()}};
                   }});
}
