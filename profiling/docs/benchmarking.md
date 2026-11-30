# Agent profiling

Run from the `nebula-agent` checkout inside Linux or WSL. The ordinary suite
uses **Python 3.9+ standard library, Make, and Linux `/proc`**. No pip packages,
Node, cloud services, model credentials, or paid requests are needed. The agent
keeps its existing build dependencies and production flags. No profiling
library is added to the runtime.

```bash
make -j2 profile-smoke          # small functional matrix, approximately 2–3 minutes
make -j2 profile                # full matrix, including 100 requested parallel runs
make -j2 profiling              # alias for profile
make -j2 profile-soak           # repeated bounded reuse and session churn
make profile-test              # sampler, mock provider, and report checks
```

## Optional smaller native builds

These targets leave the normal `-O2` build, `./nebula`, and `obj/` unchanged:

```bash
make -j2 build-size       # -Os and unused-section removal; system curl
make -j2 build-size-lto   # also enable GCC link-time optimization
make -j2 build-slim       # LTO agent plus private HTTP(S)-only libcurl
make profile-size-benchmark # interleaved single-TUI measurements, 3 repetitions
make profile-curl-checks    # localhost HTTPS transport compatibility checks
```

Run the resulting TUI directly, for example `profiling/build/slim/nebula`.
Add `--serve` for the Runtime API. Ordinary profiling accepts these binaries:

```bash
make profile-smoke PROFILE_BINARY=profiling/build/slim/nebula
make profile PROFILE_BINARY=profiling/build/slim/nebula PROFILE_ARGS='--suite custom --mode hook --concurrency 100 --rounds 3 --hold-seconds 3 --reply-bytes 1048576 --chunk-bytes 4096'
```

The size/LTO builds require the existing GCC toolchain with LTO support. The
slim target additionally needs **CMake 3.24+, pkg-config, and development headers
for OpenSSL, nghttp2, libidn2, libpsl, zlib, Brotli, Zstandard and Kerberos/GSSAPI**.
On Ubuntu these are `cmake pkg-config libssl-dev libnghttp2-dev libidn2-dev
libpsl-dev zlib1g-dev libbrotli-dev libzstd-dev libkrb5-dev`. Install missing
packages yourself; the target never invokes a package manager or sudo.
HTTPS checks additionally use the **openssl command-line tool**. The normal
profiling suite still only needs its previously documented dependencies.

Slim curl's first build downloads the pinned curl 8.22.0 source archive over
HTTPS and verifies its hard-coded SHA-256 before extraction. It builds and
installs only under ignored `profiling/build/`; subsequent builds reuse the
archive. No system library is replaced. HTTP/HTTPS, TLS verification, HTTP/2,
IPv6, threaded DNS, proxies, IDN, cookies, public-suffix handling, HTTP
authentication including GSSAPI/NTLM, and gzip/Brotli/Zstandard remain enabled.
The builder checks the resulting protocol/feature list and fails if required
features are missing. Non-HTTP protocols are deliberately unavailable in this
optional build. See the [curl build guide](https://curl.se/docs/install.html).

The private curl library is shared, located through `$ORIGIN/curl/lib`. Keep the
`slim/nebula` binary with its `slim/curl/lib/` directory when moving it. Existing
system TLS/encoding/authentication libraries are still required. This is not a
fully static or dependency-free distribution. A custom curl build also needs
its own security updates: review curl releases and update both VERSION and
SHA256 in `build_slim_curl.py`, then rebuild. Distro curl security updates alone
do not update this private library.

For development headers extracted to a local prefix, the optional
`SLIM_CURL_DEPENDENCY_PREFIX=/path/to/usr` adds a CMake search prefix; local
libidn2 headers can use the already installed system libidn2 runtime. No packages
are fetched automatically. Default builds use system development packages.

The single-TUI benchmark uses an isolated HOME/chat in a real PTY, a Python
localhost **HTTP** provider, one exact 4096-byte answer, and five seconds settling.
It checks the persisted answer and clean exit, records binary hashes, dependency
lists, CPU, raw smaps and per-build medians, and refuses existing output folders.
Use `PROFILE_ARGS='--repeats 5 --output profiling/results/my-size-run'` to customize.
RSS includes shared pages; raw PSS/private page counters are also preserved.
The separate curl probe verifies rejection of untrusted certificates and wrong
hostnames, trusted local HTTPS chunked SSE, redirects, gzip decoding and Basic
authentication. It checks HTTP/2 build support, but the Python server speaks
HTTP/1.1; it does not test HTTP/2 negotiation or live Kerberos/proxy servers.
These probes test libcurl directly, not Nebula's full provider protocol over TLS.
The slim comparison also updates curl from the installed distro version; its
measured difference cannot be attributed solely to disabling protocols.

## Runtime protections and regression checks

The runtime retains its original normal HTTP worker count. Its listen backlog
is 256, the normal admission lane holds at most 256 accepted connections
(running plus waiting), and one additional worker handles rejection responses.
The rejection lane holds at most 32 connections. Excess accepted requests receive
HTTP `503`, JSON error `runtime_overloaded`, and `Retry-After: 1`; their route
logic never runs. At saturation of both lanes, accepting is paced by the rejection
worker. Network/client timeouts still apply to connections waiting outside the
runtime. These are connection limits, not limits on webhook fanout LLM workers.
Long-lived SSE connections are limited to the normal pool's maximum minus four,
leaving workers for approvals and cancellation. The stream limit depends on the runtime worker pool; webhook fanout is
independent of that connection limit.
The profiling client retries only explicit `runtime_overloaded` responses with
`Retry-After`, within its request deadline. JSON records the admission retry count
separately from successful turns, errors and actual provider overlap.

Active turns remain fully replayable. Completed SSE history retains at most
256 KiB or 256 events per bus, except that connected readers pin their unread
output until they consume it or disconnect. Slow readers therefore lose no text.
An active turn or a stalled reader can temporarily exceed this completed-history
budget; it is not a hard cap on total agent memory. Request write timeouts bound
blocked sockets, and disconnecting releases the reader's pins.

`GET /chat/:name/events` resumes the current active hook/background turn, then
follows live events. Use `GET /chat/:name` for full durable completed history.
`GET /chat/:name/events?replay=tail` requests the retained completed tail. When
older frames were discarded, it starts with `type: replay_reset`,
`history_required: true`; this optional consumer must reload durable history
instead of treating the tail as a full answer. Foreground `/stream` reconnects
still replay the entire active turn. No disk spool or new runtime library is used.

Authenticated `GET /diagnostics/resources` reports live sessions, mutex/hook
registry entries and event replay bytes/events. The profiler captures these at
idle and fails a workload if idle mutex/hook owners survive, deleted sessions
remain, or completed replay exceeds its budget. This checks ownership directly;
native RSS can stay above startup because the allocator retains freed pages.

Compare two native runs on the same machine with identical workloads/settings:

```bash
make profile-smoke PROFILE_ARGS='--output /tmp/nebula-before'
# Build your change, then run the identical command with a fresh output directory.
make profile-smoke PROFILE_ARGS='--output /tmp/nebula-after'
make profile-compare PROFILE_BASELINE=/tmp/nebula-before PROFILE_RESULT=/tmp/nebula-after
```

Comparison refuses failed/partial/instrumented runs, changed workloads or machine
capacity, and reduced minimum actual provider overlap. RAM limits are baseline
times 1.25 plus 8 MiB; CPU is baseline times 1.5 plus 0.25 seconds; p95 latency
is baseline times 1.5 plus 0.5 seconds. Native idle retention above 1 MiB/wave
fails comparison. These generous noise margins are regression guards, not targets
for optimal performance. `comparison.json` and `comparison.md` retain every check.
Accept a new baseline only after reviewing changes and repeating noisy failures;
the tool never silently updates it.

Run the harness tests and deterministic smoke matrix locally. The optional
manual GitHub workflow runs the native 100-agent matrix and sanitizer soak.

For a release baseline, run the same suite against the qualified executable by
setting `PROFILE_BINARY` to its absolute path. Keep the report and machine
metadata next to the release evidence. The smoke suite measures fixture
correctness, latency, memory, CPU, and provider request bytes. For a synthetic
check of usage accounting, run `make profile-tui-history` with the same binary.
Its token counts come from the fixture provider. Real-model task success, token
consumption, and billing need a separate model-backed run.

Each scenario starts a fresh real `nebula --serve`, its own localhost Python
SSE provider, temporary HOME/config/workspace, ephemeral ports, and a local
authentication token. It drives the real agent loop, persistence, tools, hooks,
and streaming transport. It never reads your chats or changes your services.
The mock provider and load generator run outside the measured process tree.
Histories are seeded to suppress unrelated background title generation; title
requests are counted separately and excluded from measured LLM overlap.

Results go into `profiling/results/<timestamp>/`; build variants and results are
Git-ignored. The output directory must be new: existing measurements are never
silently overwritten. Configuration, binary SHA-256, Git revision/dirty state,
CPU affinity, kernel, memory availability and cgroup limits accompany each run.
Temporary workspaces/process groups are cleaned up on success and failure.

## Workloads

| Scenario | Purpose |
| --- | --- |
| Sequential | No overlapping agent turns; repeated requests in one session |
| Chat 1 / 10 / 25 / 50 / 100 | Independent concurrent sessions and HTTP SSE readers |
| Configured hooks at those loads | Same chat workload with claimed webhook hooks enabled, without firing them |
| Hook fanout at those loads | One real webhook triggers independent agent turns across all claiming sessions |
| Mixed 100 | 50 direct chat turns and 50 webhook-driven turns concurrently |
| Tool loop 100 | ListFiles, ReadFile, Bash, then answer: four real model requests per turn |
| Long context 100 | 256 KiB seeded history per session: serialization, copying and persistence pressure |
| Large reply 100 | 1 MiB responses with incremental SSE: response and replay-buffer pressure |
| Slow readers 25 | Delayed readers of 512 KiB streams to expose replay/backpressure costs |
| Reuse soak | Same session IDs, same bounded histories; repeated load/idle waves |
| Session churn | New session IDs each wave, deleted through the real API before idle measurement |
| Hook reuse / hook churn | The same retention experiments through webhook fanout, including hook event buffers and per-session ordering state |

Requested concurrency and **measured simultaneous provider requests** are
different report fields. On a machine with a small HTTP worker pool, 100 clients
may produce fewer than 100 active LLM requests. This is reported explicitly,
not counted as 100-way overlap. Webhook fanout exercises the agent workers
without keeping an HTTP SSE handler open for every turn. Increase mock hold
time for a custom experiment if session startup prevents full overlap.

There is also an opt-in transport capacity experiment:

```bash
make -j2 profile-scaled
```

It builds a separate `profiling/build/scaled/nebula` with 128 HTTP workers. This
is **a different transport configuration**, not a performance claim about the
default binary. Its baseline includes that pool's overhead. It does not change
production flags, objects, binaries or worker-pool settings.

## Custom runs

```bash
make profile PROFILE_ARGS='--suite custom --concurrency 100 --hold-seconds 3'
make profile PROFILE_ARGS='--suite custom --concurrency 100 --mode hook --hold-seconds 3'
make profile PROFILE_ARGS='--suite custom --concurrency 25 --tools --rounds 10'
make profile PROFILE_ARGS='--suite custom --concurrency 100 --mode hook --churn --rounds 20'
make profile PROFILE_ARGS='--suite custom --concurrency 10 --context-bytes 262144 --reply-bytes 1048576'
make profile PROFILE_ARGS='--suite custom --concurrency 10 --rounds 20 --output /tmp/my-nebula-profile'
make profile-smoke PROFILE_ARGS='--sample-seconds 0.1 --settle-seconds 3.5'
make profile PROFILE_BINARY=/absolute/path/to/nebula
```

`PROFILE_ARGS` is passed to the Python runner; inspect all options with
`python3 profiling/run.py --help`. Timing settings must be nonnegative (sample
interval and timeout must be positive). A socket is selected ephemerally and
released immediately before runtime startup; an unrelated process taking that
port is a startup failure, not a reason to bind a public interface.
Workload overrides require `--suite custom`, so a matrix run never silently
ignores your requested concurrency or payload size. Custom runs also support
`--chunk-bytes`, `--chunk-delay`, `--reader-delay` and `--churn`.

The default 3.5-second idle period allows the HTTP pool's 3-second excess-worker
timeout to expire. Shortening it is useful for fast validation but changes what
"retained memory" means. Reuse histories are reset only after the previous wave
is fully idle, inside the isolated fixture directory. This separates unbounded
history growth from process retention. Auto-compaction is disabled for these
controlled context sizes; these are not compaction or model-quality benchmarks.

## Reading the results

Start with `report.md`, which links per-scenario JSON and dependency-free SVG
RSS and CPU traces. Each scenario also writes:

- `samples.csv`: timestamps, phase, runtime RSS/high-water RSS/virtual size,
  anonymous/file/shared RSS, swap, threads, CPU seconds, and child-process totals.
- `result.json`: throughput, p50/p95 latency, p95 first text, actual provider
  overlap and request counts, runtime exit status, retention slope and warnings.
  Failed clients include per-chat exception tracebacks; stress failures retain
  partial samples instead of discarding their resource measurements.
- `startup.smaps.txt`, `baseline.smaps.txt`, `peak.smaps.txt`, `idle-N.smaps.txt`,
  `final.smaps.txt`: raw mappings for independent inspection.
- Mapping summaries: RSS, PSS, private dirty/clean pages and reserved size for
  heap, anonymous mappings, stacks, libraries, files and other mappings; largest
  resident mappings are included.
- Runtime and provider logs, plus profiler artifacts when enabled.

CPU 100% means one fully busy logical core; it can exceed 100% under parallel
load. CPU seconds are less sensitive to mock latency than average CPU percent.
The average uses runtime CPU deltas during active waves; total CPU, including
idle/setup between waves, is recorded separately. Python CPU is excluded.
Process-tree RSS can double-count shared pages, so use root RSS and
PSS for attribution. Very short-lived tool children can fall between samples;
their reaped CPU time is retained separately in the CSV. Child processes are
discovered once per second to limit sampler overhead.

RSS is resident physical memory, PSS apportions shared pages, and virtual size
includes uncommitted thread stacks and allocator reservations. `[heap]` alone
is **not** total C++ heap memory: glibc worker arenas and thread stacks often
appear as anonymous mappings. `/proc` cannot assign anonymous pages to exact
C++ types. Heaptrack supplies that next level of attribution.

Sampling adds overhead and may miss short peaks. Comparisons should use the
same sample interval, idle delay, binary/configuration and machine. The default
matrix deliberately includes large payloads; 100 large contexts/replies can
consume hundreds of MiB or more. Use the smoke suite before the full matrix.
The summary table uses the kernel RSS high-water mark to include peaks between
samples; graphs and mapping snapshots remain sampled observations.

## Leak detection and allocation call stacks

Rising idle RSS is an investigation signal, **not proof of a leak**. The report
fits KiB/wave and R² after discarding two warm-up waves. The default threshold
is 1024 KiB/wave; change it with `--growth-kib`. Thread caches, glibc arenas,
reachable event buffers and per-session registries can retain memory without
being unreachable. Both fixed-session reuse and create/delete churn help
distinguish those effects. Threshold warnings do not pretend to be sanitizer
findings or turn ordinary allocator caching into a failing benchmark.

For stronger checks and allocation ownership, use these optional targets:

| Target | Extra profiling dependency | Output |
| --- | --- | --- |
| `make -j2 profile-leaks` | GCC/Clang AddressSanitizer, LeakSanitizer and UBSan runtimes (normally supplied with the compiler toolchain) | Instrumented reuse/churn runs; sanitizer logs; nonzero exit on detected errors/leaks |
| `make -j2 profile-heap` | **Heaptrack** (`heaptrack`; `heaptrack_print` for text analysis) | Allocation lifetime, peak heap and allocation stack traces |
| `make -j2 profile-memcheck` | **Valgrind** with Memcheck | Full leak classifications; nonzero exit for definite/indirect leaks and invalid accesses |
| `make -j2 profile-cpu` | **Valgrind** with Callgrind | `callgrind.out` per scenario for CPU/instruction attribution |
| `make -j2 profile-perf` | Linux **perf**, with permission to collect performance events | `perf.data` per scenario; native sampled CPU call stacks |

These tools are **optional, never installed automatically, and not linked into
the production agent**. Symbol builds use `-O2 -g -fno-omit-frame-pointer` in
`profiling/build/debug`; sanitizers use a separate `-O1` build in
`profiling/build/asan`. Initial compilation takes longer. Sanitizer/Valgrind
memory and timing are instrumented results, not comparable to native RSS/CPU.
The sanitizer build retains compiler warnings without promoting them to errors
(GCC can warn inside optimized standard-library regex templates under ASan);
production and ordinary symbol builds retain `-Werror`.
The leak target uses small controlled workloads and clean shutdown, because
SIGKILL prevents final leak analysis. Forced shutdown is reported as failure.
LSan detects unreachable allocations; it cannot label growing reachable global
caches as leaks. No sanitizer suppression file hides findings.

```bash
heaptrack_print profiling/results/<run>/allocation-hotspots/heaptrack*.gz > allocations.txt
callgrind_annotate profiling/results/<run>/allocation-hotspots/callgrind.out
perf report -i profiling/results/<run>/allocation-hotspots/perf.data
make profile-report PROFILE_RESULT=profiling/results/<run>
```

If perf is unavailable or permission-restricted, use Callgrind; the suite never
changes kernel permissions. Valgrind/Heaptrack runs can take substantially
longer; the Memcheck/Callgrind targets allow a 600-second request timeout.

## Using evidence to reduce RAM

Compare identical workloads, compiler flags, binaries and settling intervals.
Record revision, environment and raw measurements alongside each local result;
a single machine's RSS is not a general memory guarantee.

On glibc the agent defaults to eight allocation arenas at startup. Explicit
`MALLOC_ARENA_MAX` or `GLIBC_TUNABLES=glibc.malloc.arena_max=...` settings take
precedence; other C libraries retain their defaults. This uses existing libc,
adds no dependency, and trades some possible allocation contention for lower
retained memory when many agent threads finish. To experiment without changing
the mock server's allocator, use `--malloc-arenas 2` with a custom workload.
The comparison tool rejects different arena arguments or inherited allocator
settings. `/diagnostics/resources` includes the selected policy and, on glibc
2.33+, arena used/free bytes and mmap bytes. These allocator counters include
bookkeeping and caches; they are not RSS or proof of a leak. Sanitizers and
replacement allocators can make them unrepresentative.

```bash
make profile PROFILE_ARGS='--suite custom --concurrency 100 --rounds 10 --reply-bytes 1048576 --chunk-bytes 4096 --hold-seconds 3 --malloc-arenas 2'
```

For allocator parameter semantics, see the
[GNU libc manual](https://sourceware.org/glibc/manual/latest/html_node/Malloc-Tunable-Parameters.html).

Compare startup, prepared-session baseline, active peak, and post-idle maps:

1. Thread count and anonymous reservations growing with concurrency suggest
   worker stacks, thread-local state or allocator arenas. Check resident pages,
   not only virtual reservations.
2. Large-reply cost exceeding short-reply cost suggests retained SSE/event
   history and duplicate response strings; inspect allocation stacks before
   reducing replay bounds or changing ownership.
3. Long-context cost points to JSON copies, request serialization and checkpoint
   buffers. Compare transient peak with memory remaining after idle.
4. Fixed-session waves stabilizing while churn grows suggests session-keyed
   registries or caches. Inspect retained keys and eviction; Memcheck may still
   classify them as reachable.
5. A stable native RSS plateau plus no LSan/Memcheck leak report is useful
   evidence for the tested workload, not a guarantee for all workloads.

This suite measures the agent engine and Runtime API used to drive it. It does
not measure terminal paint costs; the existing TUI PTY/resize tests cover that
different concern. All workloads and hooks are deterministic local fixtures.

Tool references: [Heaptrack](https://github.com/KDE/heaptrack),
[Memcheck manual](https://valgrind.org/docs/manual/mc-manual.html),
[LeakSanitizer](https://clang.llvm.org/docs/LeakSanitizer.html).

## Replay-channel allocation attribution

Run `make profile-events` to compare the historical SSE queue against the
current structured queue. This optional fixture requires **Linux/glibc**
(`mallinfo2` and `/proc`), the existing C++ compiler, Python and Git; no extra
package is needed. Override the historical source with
`PROFILE_ARGS='--baseline-ref <commit> --output profiling/results/<new-name>'`.

It creates 25 channels with 512 text events of 1 KiB each (512 KiB per channel),
pins slow readers, completes and drains the channels, and releases them.
Three alternating process runs report median live heap, free allocator space,
and resident memory. Raw samples and the baseline header are saved alongside
the summary. This is an isolated queue fixture, **not** a full-agent benchmark
or a single-agent idle measurement.

The explicit `malloc_trim(0)` phases help separate allocated event storage
from free pages retained by glibc. They do not change the agent's allocator
policy, and those trimmed samples must not replace native runtime RSS results.
Use matching full-agent slow-reader runs to verify the end-to-end effect.

### Allocator attribution without extra packages

`make profile-events` isolates replay storage against the recorded pre-refactor
Git revision. `make profile-heap-probe` runs the 25-agent, 512-KiB slow-reader
workload with glibc live/free arena counters saved as CSV. Use
`PROFILE_BINARY=<path>` to probe a preserved binary and
`PROFILE_ARGS="--output profiling/results/<new-directory>"` to name a run.

These optional diagnostics need Linux/glibc, Python 3, Git, and the existing
C/C++ compiler toolchain. They add no runtime dependencies. The heap probe uses
LD_PRELOAD and adds a sampling thread: its CPU/RSS numbers are instrumented and
must not be used for native performance comparisons. The comparator rejects
reports marked `native_performance_comparison: false`. Live heap, free arena
space and RSS measure different things; freed arena space is not a memory leak.

## Single-TUI retained history memory

```bash
make profile-tui-history
make profile-tui-history PROFILE_ARGS='--rounds 35 --repeats 2'
# Replay a saved chat in an isolated temporary HOME (original stays read-only):
make profile-tui-history PROFILE_ARGS="--seed-session /absolute/path/chat.json --rounds 10 --repeats 2 --scenarios large-tools-attribution"
# Diagnostic comparison; only the temporary seed loses attribution:
make profile-tui-history PROFILE_ARGS="--seed-session /absolute/path/chat.json --strip-seed-attribution --rounds 10 --repeats 2 --scenarios large-tools-attribution"
# Optional allocator counters; adds a thread, so keep separate from native comparisons:
make profile-tui-history PROFILE_ARGS='--heap-probe --rounds 35 --repeats 1'
```

This Linux/WSL benchmark drives the real TUI through a PTY and a localhost
OpenAI-compatible SSE mock. Each turn executes one actual `read_file` and two
provider requests. Controls use 64-byte or 16-KiB tool results; the attribution
case adds a growing per-message token map while preserving identical totals.
It validates full tool results, persisted replies, request counts, measured
usage and attribution before accepting results. Auto-compaction is disabled.
No paid requests, production configuration, or runtime changes are involved.

Outputs include `report.md`, binary hash/revision, per-turn RSS, kernel peak,
PSS/smaps, process I/O counters, ledger sizes and post-`/new`/`/usage` snapshots.
`wchar` measures bytes passed to writes, including terminal output and backups;
it is not physical disk traffic. `/new` clears active history but leaves saved
sessions, which `/usage` subsequently reads. RSS includes shared pages.
The mock omits TLS and real provider/library behavior. The optional glibc probe
requires GCC and exports allocator counters separately. `--arena-max` is an
experimental child-process override, not a production recommendation.

Seeded runs copy conversation content and usage fields into temporary storage,
then delete that copy; reports export only measurements and the chat hash.
They intentionally use mock configuration rather than restoring the user's
provider, hooks, credentials or capabilities.

### Bounded cycles and TUI versus HTTP

```bash
make profile-tui-history PROFILE_ARGS='--cycles 8 --rounds 10 --repeats 1 --scenarios large-tools-attribution --settle .5'
make profile-tui-history PROFILE_ARGS='--mode http --cycles 8 --rounds 10 --repeats 1 --scenarios large-tools-attribution --settle .5'
# Exercise streamed headings, lists, tables and code fences as well:
make profile-tui-history PROFILE_ARGS='--cycles 6 --rounds 5 --repeats 1 --reply-bytes 32768 --scenarios large-tools-attribution --heap-probe --settle .5'
```

Combine these options with `--seed-session` to replay a saved transcript.
Each cycle completes all tool turns, releases the active history, resets the
**temporary** saved files to exactly the same seed, and reloads it without
restarting the process. Attribution starts at the same size each cycle.
This distinguishes increasing saved conversation size from a retained-memory
trend. The TUI releases via `/new` and reopens via `/chats profile`; HTTP uses
DELETE and recreates the session, so their release semantics are not identical.
The headless server has its normal worker/thread configuration; its absolute
RSS is not expected to equal TUI RSS. It also exports resource/allocator
counters at checkpoints. Optional heap-probe samples are attached to idle
snapshots, with timestamps and a freshness check; glibc arena-live counters
must be interpreted with mmap bytes too. A plateau does not rule out every
leak, especially reachable caches, unsampled peaks or different providers.

`--tool-mode mixed` alternates `read_file` with a safe `cat` Bash command.
The TUI harness waits for final stream redraw before issuing menu commands;
persisted completion alone is not a terminal-idle signal. Add
`--heap-probe --trim-at-end` for an explicit diagnostic `malloc_trim(0)` after
all cycles. Only the opt-in preload probe performs that operation, when the
harness creates a request marker in its results directory. Ordinary runs and
the production allocator never trim. Before/after snapshots show reclaimed RSS
and allocator counters; this experiment is not a proposed production patch.

### Usage-storage fix validation

`--compact-seed` prepares only the temporary benchmark fixture offline, keeping
consumed token fields in its request ledger and dropping its duplicate usage log.
It requires a seed with a request ledger; the original files remain untouched.
This allows historical workloads to exercise the compact storage format without
shipping a legacy conversion path in the runtime.

```bash
make profile-tui-history PROFILE_ARGS='--seed-session /absolute/path/chat.json --compact-seed --rounds 10 --repeats 2 --scenarios large-tools-attribution'
```

New records use one request ledger and compact usage fields. Runtime migration
and automatic migration backups are intentionally omitted: historical chat
compatibility is not required for this project. Existing chats are not deleted.

## Capability reload microbenchmark

`make profile-capabilities` measures 1000 unchanged catalog accesses with 32
4 KiB skill definitions in an isolated temporary workspace. It verifies snapshot
reuse and prints median/p95 latency plus process RSS before, after warmup, and
after repeated access. This measures discovery/content checks, not agent workload
RAM or the TUI. References/assets are outside the discovery scan.

Local WSL run (2026-10-07, ordinary `-O2`): median 228 us, p95 355 us;
RSS 9,728 KiB before discovery, 12,800 KiB after warmup and after 1000 accesses.
The first-use increase includes shared crypto/library pages and catalog allocation;
this microbenchmark does not attribute those costs or establish whole-agent RAM.

Capability/MCP reload smoke verification (2026-10-07): `make profile-smoke`
passed all scenarios, including 4-agent overlap, five session-reuse/churn waves,
and five hook-reuse waves. Final HTTP-runtime RSS was roughly 17–20 MiB total.
Raw report: `profiling/results/20261007-144315-347307-198495/report.md` (ignored
local artifact). This does not cover real MCP-provider memory or TUI workloads.

Live hook reload verification (2026-10-07): the full agent suite and
`make profile-smoke` passed after adding reconciliation to the existing hook
worker. Four-agent HTTP scenarios ended at roughly 17–19 MiB total RSS; five
hook-reuse waves ended at 17.8 MiB. No extra watcher thread is created.
Report: `profiling/results/20261007-153727-542810-220064/report.md` (ignored).
The catalog microbenchmark remained at 12,928 KiB after warmup and 1000 reads
(median 231 us, p95 344 us). These are HTTP/catalog measurements, not TUI or
real Telegram/MCP-provider memory measurements.

`make profile-conversation-screen` compares idle and post-workload RSS for normal
and persistent conversation screens (three interleaved runs each), using the
same saved history and an offline 400-line response. It also checks idle
scrolling, multiline resize, menus and disabling the mode. No paid API is used.

### Tool catalog size

`make profile-tool-catalog` reports serialized schema bytes for the ordinary
agent and the bundled Configurer in an isolated fixture. These are JSON bytes,
not provider-specific token counts or whole-request sizes. Configuration schemas
must contribute zero bytes to the ordinary agent. The same fixture verifies
inspection, validation, profile switching, credential omission, and lazy reload.

## Local coding tasks

Run in Linux or WSL with Python 3, GNU time, Make, a C compiler, and a local
Ollama server. Set the server context to 8192 tokens. Pull a tool-capable model
such as qwen3:8b and get its full digest from the local list endpoint.

~~~sh
curl http://127.0.0.1:11434/api/tags
python3 -B profiling/coding_tasks/run.py --binary ./nebula --model qwen3:8b --model-digest FULL_DIGEST --prompt-suffix /no_think --output profiling/results/coding-local-001
~~~

Each task gets a fresh workspace, one prompt and an independent grader. The
grader checks behavior and catches changes outside the allowed paths. Empty
lock files created by Nebula when editing those paths are recorded separately. Raw
batch events, grader logs, final files, binary hashes and model identity are
saved under a new output directory. The command exits nonzero on a failed
task. Pass `--task` to run one case.

The JSON summary includes provider-reported tokens, tool calls, transport
retries, wall time and peak job RSS, excluding model server memory. Token
totals are incomplete if the provider reports missing usage. The Agent uses
its write sandbox and a profile limited to file tools and Bash. Configure
Ollama for local inference. Keep hardware and server settings fixed for
latency comparisons. The example pins Qwen3’s non-thinking prompt setting.

### Regression eval on any model

`run.py` pins one local model for reproducible measurements. Before a release,
or after changing prompts, compaction or a provider adapter, run the same
three graded tasks on the models you ship with:

~~~sh
make eval MODEL=claude-agent/claude-haiku-5-5 EVAL_OUT=eval/haiku-new
make eval MODEL=claude-agent/claude-haiku-5-5 EVAL_OUT=eval/haiku-next BASELINE=eval/haiku-new/summary.json
~~~

`profiling/coding_tasks/eval.py` takes any `provider/model` from `/models` and
uses your saved sign-ins. Each task runs `--repeat` times (default 3) in a fresh
copy of its fixture with the sandbox, an explicit tool profile and a dollar cap
per attempt (`--max-cost`, default $1). The batch chats it creates are deleted.
`summary.json` records the success rate, median time and tokens, and total cost
per task. With `--baseline`, a task whose success rate falls by more than
`--tolerance` (default 0.34, one attempt in three) is a regression and the
command exits 1; token changes are shown but never fail the run.

On 2026-11-27 both `opencode-go/deepseek-v4.1-flash` and
`claude-agent/claude-haiku-5-5` passed all three tasks once. Claude Code used
two to three times the tokens, because the CLI receives the whole transcript
with every request.
