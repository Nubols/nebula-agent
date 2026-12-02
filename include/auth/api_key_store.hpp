#pragma once

#include <string>

// API keys saved through /auth and the Desktop/Web settings forms: one
// owner-only (0600) JSON file per provider at NUBOLS_DIR/oauth/<id>.json, or
// the OS keychain through NUBOLS_CREDENTIAL_HELPER (see docs/environment.md).
// Neither the browser nor Cloud ever receives a stored key back.

// True when NUBOLS_CREDENTIAL_HELPER names an absolute helper program.
bool credential_helper_enabled();

// The stored key for a provider ID, or "" when none is stored or unreadable.
std::string stored_api_key(const std::string& id);

// Saves the key atomically. Returns false for an empty key or on failure.
bool save_api_key(const std::string& id, const std::string& api_key);

// Removes any stored key. Idempotent.
void clear_api_key(const std::string& id);
