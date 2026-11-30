#pragma once

#include <string>
#include <vector>

// Headers required by provider-specific routing and attribution policies.
// OpenCode Go uses one stable session ID per Nebula conversation so its
// gateway can preserve routing affinity and optimize prompt caching.
std::vector<std::string> provider_request_headers(const std::string& provider, const std::string& chat_name);
