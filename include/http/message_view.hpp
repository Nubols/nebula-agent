#pragma once

#include "json.hpp"

using json = nlohmann::json;

// Converts stored chat messages into the HTTP API view by folding tool_use /
// tool_result records into assistant tool_calls.
// `hide_thinking` (/config "Hide thinking") leaves the model's thinking out.
json collapse_messages_for_api(const json& raw, bool hide_thinking = false);
