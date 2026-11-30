#include "tools/registry.hpp"

#include <algorithm>
#include <filesystem>
#include <mutex>

ToolRegistry& ToolRegistry::instance() {
    static ToolRegistry registry;
    return registry;
}

void ToolRegistry::register_tool(Tool tool) {
    std::unique_lock<std::shared_mutex> lock(mtx_);
    std::string name = tool.name;
    tools_.insert_or_assign(std::move(name), std::move(tool));
}

void ToolRegistry::remove(const std::string& name) {
    std::unique_lock<std::shared_mutex> lock(mtx_);
    tools_.erase(name);
}

void ToolRegistry::remove_prefix(const std::string& prefix) {
    std::unique_lock<std::shared_mutex> lock(mtx_);
    for (auto it = tools_.begin(); it != tools_.end();) {
        if (it->first.compare(0, prefix.size(), prefix) == 0)
            it = tools_.erase(it);
        else
            ++it;
    }
}

void ToolRegistry::replace_prefix(const std::string& prefix, std::vector<Tool> tools) {
    std::unique_lock<std::shared_mutex> lock(mtx_);
    for (auto it = tools_.begin(); it != tools_.end();) {
        if (it->first.compare(0, prefix.size(), prefix) == 0)
            it = tools_.erase(it);
        else
            ++it;
    }
    for (auto& tool : tools) {
        std::string name = tool.name;
        tools_.insert_or_assign(std::move(name), std::move(tool));
    }
}

std::optional<Tool> ToolRegistry::find(const std::string& name) const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto it = tools_.find(name);
    if (it == tools_.end())
        return std::nullopt;
    return it->second;
}

bool ToolRegistry::requires_explicit_enable(const std::string& name) const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    const auto it = tools_.find(name);
    return it != tools_.end() && !it->second.default_enabled;
}

json ToolRegistry::definitions() const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    json arr = json::array();

    for (const auto& [_, tool] : tools_) {
        arr.push_back({{"name", tool.name}, {"description", tool.description}, {"parameters", tool.schema}});
    }

    std::sort(arr.begin(), arr.end(), [](const json& left, const json& right) {
        return left.value("name", "") < right.value("name", "");
    });

    return arr;
}

void register_tool(const Tool& tool) {
    ToolRegistry::instance().register_tool(tool);
}

json get_tools_json() {
    return ToolRegistry::instance().definitions();
}

std::string resolve_tool_path(const ToolContext& context, const std::string& path) {
    const std::filesystem::path requested(path);
    if (requested.is_absolute() || context.working_directory.empty())
        return path;
    return (std::filesystem::path(context.working_directory) / requested).lexically_normal().string();
}
