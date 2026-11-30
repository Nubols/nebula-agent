#pragma once
#include "json.hpp"
namespace tui {
// Pure presentation of a runtime context snapshot; does not read session state.
void render_context(const nlohmann::json& snapshot);
} // namespace tui
