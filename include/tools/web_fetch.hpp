#pragma once

#include <cstddef>
#include <string>

#include "json.hpp"

constexpr std::size_t MAX_TOOL_OUTPUT = 100000;

nlohmann::json web_fetch(const std::string& url);
nlohmann::json handle_web_fetch(const nlohmann::json& args);
