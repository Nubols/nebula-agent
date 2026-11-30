#pragma once
#include "tools/registry.hpp"
namespace nebula::runtime {
// Runtime view combining native tools and the cwd-specific MCP catalog.
json available_tools_json(const std::string& cwd = "");
std::optional<Tool> find_tool(const std::string& name, const std::string& cwd = "");
} // namespace nebula::runtime
