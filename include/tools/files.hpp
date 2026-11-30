#pragma once

#include "json.hpp"

#include <cstddef>

struct ToolContext;

constexpr std::size_t DEFAULT_FILE_OUTPUT_BYTES = 100000;
constexpr std::size_t MAX_FILE_OUTPUT_BYTES = 200000;
constexpr std::size_t MAX_EDIT_FILE_BYTES = 10 * 1024 * 1024;

nlohmann::json handle_read_file(const nlohmann::json& args);
nlohmann::json handle_read_file(const nlohmann::json& args, const ToolContext& context);
nlohmann::json handle_edit_file(const nlohmann::json& args);
nlohmann::json handle_edit_file(const nlohmann::json& args, const ToolContext& context);
nlohmann::json handle_search_files(const nlohmann::json& args);
nlohmann::json handle_search_files(const nlohmann::json& args, const ToolContext& context);
nlohmann::json handle_list_files(const nlohmann::json& args);
nlohmann::json handle_list_files(const nlohmann::json& args, const ToolContext& context);
