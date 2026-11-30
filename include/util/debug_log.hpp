#pragma once

#include "json.hpp"

#include <filesystem>
#include <string>

namespace nebula::debug {

// Debug logging is opt-in and process-wide. Records are JSON Lines so humans
// can tail them while scripts can parse them. Sensitive field names are
// recursively redacted by the sink.
void initialize(const std::filesystem::path& path);
void shutdown() noexcept;
bool enabled() noexcept;
std::filesystem::path path();
void write(const std::string& event, const nlohmann::json& fields = nlohmann::json::object()) noexcept;

} // namespace nebula::debug
