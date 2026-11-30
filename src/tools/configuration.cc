#include "runtime/configuration/configuration.hpp"
#include "runtime/documentation.hpp"
#include "tools/registry.hpp"

void register_configuration_tools() {
    json topics = json::array({""});
    const auto documentation = nebula::runtime::documentation_index();
    for (const auto& entry : documentation["topics"])
        topics.push_back(entry["topic"]);

    Tool inspect{"inspect_configuration",
                 "Inspect effective session settings and their sources, active rules, available capabilities, and reload diagnostics. "
                 "Credentials are omitted.",
                 {{"type", "object"},
                  {"properties",
                   {{"documentation",
                     {{"type", "string"},
                      {"enum", topics},
                      {"description",
                       "Omit or use an empty string to inspect the actual setup. Use a listed topic to read that bundled guide."}}}}},
                  {"additionalProperties", false}},
                 [](const json& args, const ToolContext& context) {
                     if (args.contains("documentation")) {
                         if (!args["documentation"].is_string())
                             return json{{"error", "documentation must be a string; omit it or use an empty string to inspect setup"}};
                         const auto topic = args["documentation"].get<std::string>();
                         if (topic.find_first_not_of(" \t\r\n") != std::string::npos)
                             return nebula::runtime::read_documentation(topic);
                     }
                     return nebula::runtime::inspect_configuration(context.session_name);
                 }};
    inspect.default_enabled = false;
    register_tool(inspect);
    Tool configure{"configure",
                   "Apply validated session settings or switch agents. Returns effective settings and provenance after reload. Empty "
                   "changes refresh and inspect capabilities. Does not run slash commands.",
                   {{"type", "object"},
                    {"properties",
                     {{"changes",
                       {{"type", "object"},
                        {"additionalProperties", false},
                        {"properties",
                         {{"auto_compact", {{"type", "boolean"}}},
                          {"hooks", {{"type", "boolean"}}},
                          {"token_budget_enabled", {{"type", "boolean"}}},
                          {"token_budget_tokens", {{"type", "integer"}, {"minimum", 50000}, {"maximum", 5000000}}},
                          {"auto_compact_tokens", {{"type", "integer"}, {"minimum", 100000}}},
                          {"scroll_chat_on_turn_end", {{"type", "boolean"}}},
                          {"conversation_screen", {{"type", "boolean"}}},
                          {"security_mode", {{"type", "string"}, {"enum", {"default", "sandbox", "full"}}}},
                          {"reasoning_effort",
                           {{"type", "string"}, {"enum", {"none", "minimal", "low", "medium", "high", "xhigh", "max", "default"}}}},
                          {"agent", {{"type", "string"}, {"description", "Available agent name, or default."}}}}}}}}},
                    {"additionalProperties", false}},
                   [](const json& args, const ToolContext& context) {
                       return nebula::runtime::configure_session(context.session_name, args.value("changes", json::object()));
                   }};
    configure.default_enabled = false;
    register_tool(configure);
}
