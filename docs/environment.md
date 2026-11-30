# Environment variables

Nebula-owned runtime settings use the `NEBULA_` prefix. Provider-specific
settings no longer read their former unprefixed names: values configured for
another program must not silently change Nebula. Update shell exports, service
configuration, and launcher settings to the names below.

## Precedence

The most specific, most deliberate source wins, the same way for every setting:

1. A command-line flag, such as `--workspace` or `--nebula-dir`.
2. An explicit in-app sign-in: `/auth opencode`, `/auth openrouter`, `/auth firecrawl`, or the
   matching Desktop/Web settings form. Stored sign-ins live beneath
   `<nebula-dir>/oauth` with owner-only permissions.
3. The provider's environment variable, such as `NEBULA_OPENCODE_GO_API_KEY`.
4. A mounted key file, such as `NEBULA_OPENCODE_GO_KEY_FILE`.
5. Project configuration, then user configuration (`config.json`).

Provider-specific sources are checked before the generic `NEBULA_API_KEY` and
`api_key` fallbacks. A sign-in ranks above the environment because launchers and
organization workspaces set environment variables as shared defaults, while a
sign-in is a person's own choice. Settings without a sign-in, such as
`NEBULA_MODEL`, follow the same order without step 2, so they override the
default saved from `/models`; the picker says so when that happens. ChatGPT
uses only its stored browser sign-in, and Claude Code owns its own login.

## Runtime settings

| Variable | Purpose |
| --- | --- |
| `NEBULA_WORKSPACE_ROOT` | Initial workspace directory; `--workspace` takes priority. |
| `NEBULA_DIR` | Persistent configuration/session directory; `--nebula-dir` takes priority. |
| `NEBULA_MODEL` | Override the global model default. |
| `NEBULA_URL` | Override the configured provider URL default. |
| `NEBULA_API_KEY` | API key fallback when a provider-specific key is unavailable. |
| `NEBULA_OPENCODE_GO_API_KEY` | OpenCode Go key; a stored member key takes priority. |
| `NEBULA_OPENCODE_GO_KEY_FILE` | Organization key file, after stored member key and provider env override. |
| `NEBULA_OPENCODE_GO_BASE_URL` | OpenCode Go gateway override; defaults to the public gateway. |
| `NEBULA_OPENROUTER_API_KEY` | OpenRouter key; a key saved with `/auth openrouter` takes priority. |
| `NEBULA_OPENROUTER_BASE_URL` | OpenRouter API override; defaults to `https://openrouter.ai/api/v1`. |
| `NEBULA_OLLAMA_BASE_URL` | Ollama's OpenAI-compatible API; defaults to `http://localhost:11434/v1`. |
| `NEBULA_FIRECRAWL_API_KEY` | Optional Firecrawl key for web tools; a key stored with `/auth firecrawl` takes priority. |
| `NEBULA_FIRECRAWL_API_URL` | Firecrawl endpoint override; defaults to the public API. |
| `NEBULA_CREDENTIAL_HELPER` | Absolute path of a program that stores keys saved with `/auth` or the settings UI in an OS keychain instead of `<nebula-dir>/oauth`; see [keychain storage](#keychain-storage). |
| `NEBULA_MODELS_PREFETCH` | Set to `0` to stop the TUI loading the `/models` list in the background at launch and after messages, which makes the picker open instantly. |
| `NEBULA_MODELS_FETCH` | Set to `0` to stop the daily background refresh of the models.dev context-window catalog. |
| `NEBULA_MODELS_URL` | Catalog URL for that refresh, such as an internal mirror; defaults to `https://models.dev/api.json`. |
| `NEBULA_COMMAND_LOGS` | Set to `0` to stop keeping the full output of long agent shell commands. By default, output beyond the 16 KiB preview is kept in `<nebula-dir>/logs/commands/` (owner-only), deleted with the chat that refers to it, and swept after 30 days. |
| `NEBULA_HTTP_PORT` | Process-only HTTP port override, 1–65535; does not modify saved configuration. |
| `NEBULA_HTTP_BIND` | HTTP bind address; default is loopback. |
| `NEBULA_HTTP_TOKEN` | HTTP bearer token override; otherwise use the protected token file. |
| `NEBULA_HTTP_ALLOWED_ORIGINS` | Comma-separated explicit CORS origins. |
| `NEBULA_RUNTIME_METADATA` | JSON installation metadata supplied by a trusted runtime launcher. |
| `NEBULA_SYSTEM_CONTEXT` | JSON deployment context supplied by a trusted runtime launcher. |

## Keychain storage

By default, API keys saved with `/auth` or the Desktop and Web settings forms
(OpenCode Go, OpenRouter, Firecrawl) are owner-only (0600) files in
`<nebula-dir>/oauth`. To keep them in an OS keychain, point
`NEBULA_CREDENTIAL_HELPER` at a helper program, much like Git credential
helpers. On Linux with GNOME Keyring or KWallet, use the included libsecret
helper (it needs `secret-tool`, from the `libsecret-tools` package):

```sh
export NEBULA_CREDENTIAL_HELPER="$PWD/scripts/nebula-credential-libsecret"
```

A helper is run as `helper get NAME`, `helper store NAME` or `helper erase NAME`,
where `NAME` is `nebula/<provider>`. `get` prints the key; `store` reads it from
standard input; each exits 0 on success. Keys never appear in arguments or the
environment. A saved key moves to the keychain the next time you save it, and a
file saved earlier keeps working until then. ChatGPT and Claude Code sign-ins
are unchanged: ChatGPT tokens stay in `<nebula-dir>/oauth`, and Claude Code
manages its own. `nebula doctor` shows which storage is active.

## Standard variables and explicit references

Standard process/terminal variables retain their standard names: `HOME`, `PATH`,
`TERM`, `EDITOR`, `VISUAL`, and `NO_COLOR`. The allocator honors the existing
system variables `MALLOC_ARENA_MAX` and `GLIBC_TUNABLES`. Those are platform
conventions, not Nebula-owned settings.

User-authored MCP environments and explicit `$VARIABLE` references in config
remain user-controlled and can refer to any environment variable. Never put
real keys or tokens in tracked examples, logs, or release packages.

## Build metadata

`NEBULA_BUILD_VERSION`, `NEBULA_BUILD_REVISION` and `NEBULA_BUILD_DIRTY` are compiled metadata macros, not supported runtime environment overrides. Use `nebula --version` to inspect the running build.

Source-export builds may supply `NEBULA_SOURCE_REVISION` (40 lowercase hexadecimal characters) and `NEBULA_SOURCE_DIRTY` (`true` or `false`) while generating the version header. A real Git checkout remains authoritative. These are build-time provenance inputs, not runtime version overrides.
