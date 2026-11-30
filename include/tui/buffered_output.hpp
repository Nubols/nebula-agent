#pragma once
#include "json.hpp"
#include <string>
#include <vector>

namespace tui {
struct BufferedRunOutput {
    std::string text;
    std::string thinking;

    struct ToolLine {
        std::string name;
        nlohmann::json args = nlohmann::json::object();
        nlohmann::json result = nlohmann::json::object();
        bool has_result = false;
    };
    std::vector<ToolLine> tools;
};
} // namespace tui
