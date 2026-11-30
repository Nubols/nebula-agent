#include "auth/firecrawl_auth.hpp"

#include "auth/api_key_store.hpp"

#include <cstdlib>

std::string firecrawl_stored_api_key() {
    return stored_api_key("firecrawl");
}

std::string firecrawl_api_key() {
    if (auto stored = firecrawl_stored_api_key(); !stored.empty())
        return stored;
    const char* env = std::getenv("NEBULA_FIRECRAWL_API_KEY");
    return env && *env ? env : "";
}

bool firecrawl_save_api_key(const std::string& api_key) {
    return save_api_key("firecrawl", api_key);
}

void firecrawl_clear_credentials() {
    clear_api_key("firecrawl");
}
