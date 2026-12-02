#pragma once

#include <string>

#include "json.hpp"

struct FirecrawlResponse {
    bool ok = false;
    long status = 0;
    nlohmann::json payload;
    std::string error;
};

// Calls a Firecrawl v2 endpoint. Cloud search and scrape support a rate-limited
// keyless tier; the key from /auth firecrawl or NUBOLS_FIRECRAWL_API_KEY is sent when configured. NUBOLS_FIRECRAWL_API_URL
// may point at Firecrawl Cloud or a self-hosted instance.
FirecrawlResponse firecrawl_post(const std::string& endpoint, const nlohmann::json& body);
