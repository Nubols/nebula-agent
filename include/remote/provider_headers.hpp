#pragma once

#include <string>
#include <vector>

std::string provider_session_affinity(const std::string& chat_name);

// Headers required by provider-specific routing and attribution policies.
// ChatGPT and OpenCode Go use persisted routing IDs. Child chats share their
// parent's affinity while ChatGPT thread IDs remain distinct.
std::vector<std::string> provider_request_headers(const std::string& provider, const std::string& chat_name);
