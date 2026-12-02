# Security policy

## Reporting

Report vulnerabilities privately using the new public repository's GitHub
Security Advisories "Report a vulnerability" action. Do not post
credentials, exploit details or private session logs in a public issue.

## Supported versions

The initial release is pre-1.0. Security fixes target the latest released version;
older releases have no promised backport support. No third-party security audit
or production certification is claimed.

## Runtime boundaries

The agent, tools, hooks and MCP processes operate with the launching OS user's
privileges. Tool approval is an application policy, not an OS isolation boundary.
Skills and instructions influence model behavior; their text is not a security
boundary. MCP servers and hook commands can execute arbitrary code.

Sandbox mode checks file-tool write paths and applies Linux Landlock write
restrictions to shell subprocesses and descendants. Workspace paths, designated
temporary directories and any configured package-cache root may be writable.
Reads and network access remain possible. Do not treat it as a complete sandbox
for hostile code. In particular, a model steered by hostile content (a web page,
a file, an MCP result) can read files the OS user can read, including keys
saved in `<nubols-dir>/oauth`, and send them over the network. Keep saved keys
in an OS keychain with `NUBOLS_CREDENTIAL_HELPER` (see `docs/environment.md`)
and use a container or VM for untrusted repositories. If Landlock cannot be applied, the shell command fails rather
than silently running without the configured restriction.

Full mode skips approval and workspace write restrictions, but configured tool
denials and unsafe-command patterns remain enforced. Default mode follows
configured permissions and approval policies. Auto-accept is permission for
execution, not proof the command is safe.

The HTTP API controls a local execution environment. Operational routes require
bearer authentication, health routes are public, and CORS is disabled unless
exact origins are configured. CORS does not replace authentication. Loopback
binding is the default. Binding to any other address requires a bearer token of
at least 32 characters (the generated token has 64); remote deployment requires deliberate network controls,
TLS termination and protection of tokens. A token holder can exercise the
runtime's exposed capabilities; do not share a token across untrusted tenants.

Configuration, OAuth tokens, session histories and full command logs are private
local data. A history or tool result may contain secrets read from files. Debug
logging redacts sensitive field names, but redaction is not a guarantee that
arbitrary content contains no secrets. Protect backups and review reports before
sharing them. Do not commit `.nubols`, `.env`, credentials or command logs.

## Cancellation and failure

Cooperative cancellation stops supported provider/tool work. SIGKILL or machine
loss cannot execute destructors; use external process/container supervision to
ensure helpers cannot outlive the job. Recovery preserves durable checkpoints;
it does not roll back filesystem effects or automatically resume tool calls.
See [reliability coverage](docs/reliability.md) for tested behavior and limits.
