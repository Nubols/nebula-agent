# Pre-release reliability gate

Run on Linux with a normal GCC/Make binary. These fixtures use temporary homes,
local HTTP providers and local MCP servers; they never use account credentials
or paid model requests. They test real runtime/tool/persistence paths with a
deterministic model driver, not the quality of a live model's decisions.

```sh
make -j2 reliability-test
make -j2 test
make reliability-soak
# Optional: use a fresh, explicit output directory
make reliability-soak SOAK_RESULTS=profiling/results/my-release-soak
```

The soak target takes several minutes. Result directories must be new. It runs
both a real PTY and HTTP, two repeats each of 64-byte and 16-KiB tool outputs,
20 turns per cycle and six cycles per process. Each turn alternates ReadFile and
safe Bash, followed by a 2-KiB Markdown response. Histories and ledgers are
validated before releasing/resetting each bounded workload.

## Fault matrix

| Case | Assertions | Fixture |
| --- | --- | --- |
| Chat Completions, Anthropic Messages, Responses/Codex shared parser, and internal SSE drop before headers, truncate a declared body, or close cleanly without a completion marker | Failure exit rather than successful partial response; pre-output disconnect can retry within budget and persist the completed answer | `provider_disconnect_test.py` |
| MCP stdio exits during a call | Prompt error, dead tools withdrawn, later explicit load reconnects; failed call is not replayed | `mcp_manager_test.cc` |
| MCP HTTP disconnects during a call | Prompt error; a subsequent call succeeds once the server is available | `mcp_manager_test.cc`, `mcp_http_fixture.py` |
| Hung providers/MCPs, delegated Bash, unanswered approvals, title and queued work | SIGINT/SIGTERM cancellation, bounded shutdown, process-tree cleanup, and documented abrupt-loss supervision boundary | `shutdown_test.py`, `batch_test.py` |
| Storage ENOSPC, failed fsync or failed rename | HTTP failure, previous text/JSON contents and revision preserved, temporary files cleaned, writes work after recovery | `persistence_fault_test.py` |
| Multiple independent writers | Settings merge, document revision conflicts, serialized chat turns, cancellable lease waits and locks released after crashes | `persistence_lock_test.cc`, `configuration_documents_route_test.py`, `cross_process_turn_test.py` |
| Repeated/concurrent coding jobs | 32 Python repairs through real read/edit/Bash tools, four overlapping requests, executable artifacts and every history verified | `reliability_workload_test.py` |
| Interrupted-turn restart | Stop during Bash with SIGTERM and SIGKILL, command cannot finish afterward, prior history survives, restarted runtime accepts another turn | `reliability_workload_test.py` |
| TUI/HTTP soak | 960 tool-bearing turns across 48 cycles; exact tools/usage/history; warmed RSS and thread retention guards | `tui_history_memory.py`, `check_reliability_soak.py` |

After excluding two warm-up cycles, the soak verifier limits released-RSS
spread to 4 MiB and positive fitted growth to 0.5 MiB/cycle, idle-thread spread
to two, and fixture peak RSS to 64 MiB. These are regression thresholds for
this bounded workload, not universal production resource limits. A slower
leak, larger real histories, TLS, live-provider behavior and longer deployments
need separate measurements.

SIGKILL of the entire job/ownership helper cannot run runtime destructors.
In particular, abrupt loss with an MCP process can require external job/container
supervision. `shutdown_test.py` deliberately verifies and cleans that boundary;
it must not be described as standalone cleanup under every possible kill.
Crash recovery preserves durable checkpoints. It does not promise to roll back
filesystem side effects or automatically resume an interrupted tool call.

## Local result: 2026-10-10

Complete agent suite, LLVM format-check and focused lint on the changed
provider/MCP adapters passed. Fault regressions were reproduced before
fixing them: clean provider EOF was treated as success, and dead stdio MCP
tools remained advertised. Text and JSON storage fault tests passed.

Both native soak modes passed, with no history/ledger assertion failures.
RSS below is the runtime process, with its default allocator, shared pages
included and no TLS. Owned helper processes are outside this RSS measurement.

| Mode / tool output | Warmed released RSS across both repeats | Peak RSS |
| --- | ---: | ---: |
| PTY / 64 bytes | 18.68–19.31 MiB | 22.01 MiB across PTY cases |
| PTY / 16 KiB | 20.10–20.93 MiB | |
| HTTP / 64 bytes | 20.94–21.29 MiB | 27.46 MiB across HTTP cases |
| HTTP / 16 KiB | 27.00–27.46 MiB | |

Warmed idle thread counts stayed at 2 (PTY) and 15 (HTTP). Largest fitted RSS
slope was 0.102 MiB/cycle. This gate found no sustained retention above its
thresholds; it does not establish zero leakage under all workloads.

Ignored raw results, including binary hashes and smaps:
- `profiling/results/reliability-tui-soak-final-20261010`
- `profiling/results/reliability-http-soak-final-20261010`

Final measured/current binary SHA256:
`f24499be84a8dbbdbcab756839dc9bafa2ad05be5c02d9df9c7c0700a012844d`.
All 17 profiling harness tests passed, including injected RSS/thread growth
that must fail the soak verifier.

These changes are validated locally; no new workspace image or production
release is published by the reliability gate.
