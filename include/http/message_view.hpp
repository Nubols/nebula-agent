#pragma once

#include "json.hpp"

using json = nlohmann::json;

// Converts stored chat messages into the HTTP API view by folding tool_use /
// tool_result records into assistant tool_calls.
json collapse_messages_for_api(const json& raw);
