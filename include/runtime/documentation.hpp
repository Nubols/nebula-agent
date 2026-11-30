#pragma once
#include "json.hpp"
#include <string>
namespace nebula::runtime {
// Trusted docs from this binary's source revision; loaded into context on demand.
nlohmann::json documentation_index();
nlohmann::json read_documentation(const std::string& topic);
} // namespace nebula::runtime
