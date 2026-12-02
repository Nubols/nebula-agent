#pragma once

#include <string>

// Firecrawl API key storage for the web tools. /auth firecrawl and the
// /auth/firecrawl HTTP endpoints persist the key beneath NUBOLS_DIR/oauth
// (0600), the same boundary as the OpenCode Go key.

// Returns the stored key, or "" when none is stored.
std::string firecrawl_stored_api_key();

// The key the web tools send: the stored key, else NUBOLS_FIRECRAWL_API_KEY.
// Returns "" when neither is set, which selects Firecrawl's keyless tier.
std::string firecrawl_api_key();

// Persists the key atomically as 0600 JSON. Returns false on failure.
bool firecrawl_save_api_key(const std::string& api_key);

// Removes any stored key. Idempotent.
void firecrawl_clear_credentials();
