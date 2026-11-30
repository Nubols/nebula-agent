#include "runtime/configuration/tool_catalog.hpp"
#include "config/mcp.hpp"
#include <algorithm>
namespace nebula::runtime {
json available_tools_json(const std::string& cwd) {
    json result = ToolRegistry::instance().definitions();
    for (auto& tool : McpManager::instance().definitions(cwd))
        result.push_back(std::move(tool));
    std::sort(result.begin(), result.end(), [](const json& a, const json& b) {
        return a.value("name", "") < b.value("name", "");
    });
    return result;
}
std::optional<Tool> find_tool(const std::string& name, const std::string& cwd) {
    if (auto native = ToolRegistry::instance().find(name))
        return native;
    return name.rfind("mcp:", 0) == 0 ? McpManager::instance().find_tool(name, cwd) : std::nullopt;
}
} // namespace nebula::runtime
