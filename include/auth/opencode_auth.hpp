#pragma once

#include <string>

// OpenCode Go API key storage. The runtime persists a member-supplied key
// beneath NEBULA_DIR/oauth (0600) — the same boundary Codex uses for its
// token — so the browser and the Cloud database never receive it. Standalone
// Web and Cloud configure it through the neutral /auth/opencode endpoints,
// which the authenticated gateway proxies without exposing the key.

bool opencode_has_credentials();

// Returns the member-supplied key, or "" when none is stored.
std::string opencode_api_key();

// Persists the key atomically as 0600 JSON. Returns false on failure.
bool opencode_save_api_key(const std::string& api_key);

// Removes any stored member key. Idempotent.
void opencode_clear_credentials();

// Reads an externally supplied key file (an organization-wide secret mounted
// into the container, referenced by NEBULA_OPENCODE_GO_KEY_FILE). Trims whitespace
// and enforces a size cap so an arbitrary mount cannot inflate context.
// Returns "" when the file is absent, unreadable, too large, or empty.
std::string opencode_read_key_file(const std::string& path);
