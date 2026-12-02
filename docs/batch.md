# Batch tasks and results

Use batch for one request without a TUI. [Configure a provider](models.md) first.

## Run a task

Start with inspection:

```sh
nubols --batch "Inspect this project and explain how to run its tests"
```

Pass `-` to read the request from stdin:

```sh
cat task.md | nubols --batch - --output json
```

Required approvals stop the job unless `--yes` is supplied. Explicit denials and sandbox restrictions still apply. For editing, choose scope and permissions deliberately:


```sh
nubols --batch "Fix the failing test and verify it" --security sandbox --yes --output json
nubols --batch "Inspect this project" --output jsonl
```

Plain `--output text` streams assistant text to stdout. Progress and diagnostics
use stderr in every mode; structured stdout contains JSON only. No TUI is started.

`json` emits one final object after owned work stops. Its `text` is the parent's
collected response, including parent continuations. `jsonl` emits one JSON object
per line as work happens, with consecutive `sequence` numbers starting at 1.
It ends with exactly one `type: "result"` object. Collect `text_delta.text` for
the parent response; final `text` is null in this streaming mode to avoid retaining
a second response copy. Delegated text is separate in `runtime_event.event`.

## Bound execution

`--timeout <seconds>` sets the whole-job deadline (default 1800); `--max-requests <count>` caps provider requests (default 100); `--max-cost <usd>` stops the job once its estimated API cost reaches that many dollars (default: no cap). These include owned delegated work and retries. The cost cap counts only priced requests (see `estimated_api_cost` below): subscription and local requests are free, and a request already sent finishes, so a job can end slightly above the cap. These flags, `--yes` and `--output` require `--batch`.

Use `--workspace` to select the boundary and `--agent` for a tool profile. Batch cannot combine with `--serve` or `--continue`. Inspect tool errors and task-specific checks before trusting the outcome.

## Final result (schema version 1)

Both modes return `schema_version`, `type`, `status`, `exit_code`, `session_id`,
`session_path`, `text`, `usage`, `reason`, `errors`, `tool_errors`, and
`permission_failures`. Before session creation, session fields are null.
Unknown usage before job initialization is an empty object, not measured zero.

| Status | Exit code | Meaning |
| --- | ---: | --- |
| completed | 0 | Runtime and owned work finished without a blocking failure |
| failed | 1 | Provider/runtime/storage failure or job deadline/request cap |
| invalid_request | 2 | Invalid arguments, empty/oversized input, or missing agent |
| permission_denied | 3 | Explicit policy denial or an approval was needed but not granted |
| input_required | 3 | A non-permission question needs interactive input |
| cancelled | 130 | SIGINT or SIGTERM cancelled work |

Completion is an execution outcome, not proof that the requested business task
was successful. Inspect the answer, tool errors and task-specific checks.
An ordinary tool error or nonzero Bash exit may be recovered from by the agent;
it is recorded in `tool_errors` even when the final status is `completed`.
Policy denials remain exit 3 even if a later answer is produced. `--yes` does not
bypass explicit tool denials, unsafe-command rules or sandbox restrictions.

`errors` entries contain `code` and `message`. `tool_errors` contain `name`,
`source_session_id` (empty for the parent), and the tool's `result`.
`permission_failures` distinguish `permission_denied` from `input_required`.
Job limits set `reason` to `time_budget`, `request_budget` or `cost_budget`; they are failures,
not user cancellations. Errors retain usage already recorded for the job.

Usage includes `requests`, `measured_requests`, `missing_usage_requests`,
`input`, `output`, `cached`, `tokens`, `estimated_api_cost`, `priced_requests`,
`subscription_requests`, and `unknown_pricing_requests`, including delegated
requests and retries. Cost is the amount the provider reported charging when it
does (Claude Code with an API key, OpenRouter), otherwise an estimate from
request-time pricing snapshots. Local models count as priced at zero. Zero
estimated cost with no priced requests does not mean free usage.
Subscription requests contribute tokens, never a subscription dollar bill.

## JSONL events

Events have `schema_version: 1`, `type`, `sequence`, and `session_id`.
Current event types are `session`, `turn_start`, `text_delta`, `tool_call`,
`tool_result`, `tool_error`, `input_required`, `error`, `diagnostic`,
`runtime_event`, and `result`. Delegated events carry `source_session_id` and
an embedded runtime event. Consumers should ignore unknown event types/fields.
Tool results may contain command output; protect result files like session logs.

Valid `--output json|jsonl` flags also select structured argument errors,
regardless of flag order. Invalid format names have no defined structured format.
Help/version are informational commands and keep their own output formats.

A broken output pipe, SIGKILL, process crash or machine loss can prevent delivery
of the final object. Consumers must reject an incomplete stream and compare the
process exit code with the final result. An output write failure exits nonzero.
JSON buffers parent response text; prefer JSONL for large streaming responses.

Run `make batch_contract_test batch_test` for deterministic local integration
coverage without accounts or paid model requests.
