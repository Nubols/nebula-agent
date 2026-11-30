#pragma once

#include "json.hpp"
#include <functional>
#include <string>

using json = nlohmann::json;

// ── Config file location ───────────────────────────────────────────────────
//
// Config is loaded by merging every config.json found between ~/.nebula/ and
// the closest .nebula/ ancestor of the current working directory, in
// outermost-to-innermost order (innermost wins for scalars; arrays are
// concatenated across all layers).
//
// ── Supported fields ──────────────────────────────────────────────────────
//
//  url          (string)   Backend endpoint.
//                          Default: "http://localhost:8000/agent"
//                          Env override: NEBULA_URL
//
//  model        (string)   Model name passed to the backend.
//                          Default: "" (backend decides)
//                          Env override: NEBULA_MODEL
//
//  api_key      (string)   API key sent in the Authorization header.
//                          Default: "" (unauthenticated)
//                          Env override: NEBULA_API_KEY
//
//  opencode_go_api_key (string)
//                          OpenCode Go API key.
//                          Env override: NEBULA_OPENCODE_GO_API_KEY
//
//  protocol     (string)   Explicit wire protocol override. Normally inferred
//                          from the selected model route.
//
//  run_token_budget_enabled (bool) Defaults to false; limits cumulative request
//                          tokens within an agent turn when enabled.
//  run_max_total_tokens (integer) Enabled budget size; default 1,000,000.
//                          Session /config may override it (50k..5M).
//
//  safe_commands   (array of string)
//                          Shell command prefixes that are always executed
//                          without asking for confirmation.
//                          Example: ["npm test", "make"]
//
//  port         (int)      HTTP API + webhook server port.
//                          Default: 7777
//
//  http_bind    (string)   HTTP bind address. Default: "127.0.0.1".
//                          Env override: NEBULA_HTTP_BIND
//
//  http_token   (string)   Bearer token for all non-health HTTP endpoints.
//                          When absent, ~/.nebula/http-token is generated.
//                          Env override: NEBULA_HTTP_TOKEN
//
//  http_allowed_origins (array of string)
//                          Exact CORS origins. Wildcards are rejected.
//                          Env override: NEBULA_HTTP_ALLOWED_ORIGINS
//
//  unsafe_commands (array of string)
//                          Shell command prefixes that always require explicit
//                          user confirmation regardless of the safe list.
//                          Example: ["git push", "deploy"]
//
// ── Env var priority ──────────────────────────────────────────────────────
//
//  env var  >  closest .nebula/config.json  >  ...  >  ~/.nebula/config.json
//
// ─────────────────────────────────────────────────────────────────────────

// Returns the merged config object for the current working directory.
// Result is cached; invalidated automatically when any config file changes.
json load_config();
// Explicit invalidation after a validated file-tool configuration edit.
void invalidate_config_cache();

// Writes cfg to ~/.nebula/config.json (the global layer only).
// Invalidates the cache so the next load_config() re-reads from disk.
void save_config(const json& cfg);

// Atomically loads the merged config, applies mutate while holding the config
// cache mutex, then writes the result to ~/.nebula/config.json.
void update_config(const std::function<void(json&)>& mutate);

// Convenience accessors (also check env vars — see above).
std::string config_get_url();
std::string config_get_model();
std::string config_get_api_key();
std::string config_get_api_key(const std::string& provider);

// The key config_get_api_key(provider) returns and where it came from: "saved
// with /auth", an environment variable name, a key file, or "configuration
// (...)". Both are empty when no key is configured. Never log the key.
struct ApiKeyResolution {
    std::string key;
    std::string source;
};
ApiKeyResolution resolve_api_key(const std::string& provider);
std::string config_get_protocol();

// Winning file layer for a scalar key; values and credentials are never returned.
// Empty means the key uses its built-in default. Environment overrides are
// reported separately by the consumer of that setting.
std::string config_value_source(const std::string& key);
