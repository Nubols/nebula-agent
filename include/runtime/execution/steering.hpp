#pragma once

// Steering: a message the user sends while a turn runs joins that turn. The
// running turn takes it before its next model request (or instead of ending),
// so tools and commands already running are never stopped.
//
// Messages wait in their owner's queue (the hook worker's chat queue) until a
// turn takes them; one no turn takes simply runs as the chat's next turn.
// Owners register a source once; the agent loop only sees this leaf.

#include "json.hpp"

#include <functional>
#include <string>
#include <vector>

namespace nebula::runtime {

// Removes and returns the chat's steered messages as transcript "user"
// messages (content = the user's text, harness = the steering note).
using SteeringSource = std::function<std::vector<nlohmann::json>(const std::string& chat)>;

void add_steering_source(SteeringSource source);

// Every steered message waiting for this chat, oldest first. Each is taken
// exactly once.
std::vector<nlohmann::json> take_steering_messages(const std::string& chat);

} // namespace nebula::runtime
