# Profiling Nebula

Developer tooling for offline performance and reliability measurements. Normal
`make` does not run profiling or require Python, Node, Valgrind or heaptrack.
Ordinary profiling uses Python 3.9+ standard library, Linux `/proc`, and local
mock providers. It does not use model credentials or paid requests.

## Run

From the checkout root:

```sh
make -j2 profile-smoke
make profile-test
make -j2 profile
make reliability-soak
```

Or use this directory's Make entry point:

```sh
make -C profiling             # smoke suite
make -C profiling test        # harness unit tests
make -C profiling profile     # full workload matrix
make -C profiling clean      # remove variant builds, retain results
```

Both entry points share the root compiler flags, sources and generated headers.
Compiler overrides such as `CXX=clang++ CC=clang` propagate to recursive Make.

## Contents

| Path | Purpose |
| --- | --- |
| `targets.mk`, `size.mk` | Profiling and optional variant-build rules |
| `run.py`, `mock_provider.py`, `metrics.py` | Offline workloads and sampling |
| `report.py`, `compare.py` | Results and regression comparisons |
| `metadata.py` | Source revision identity, with archive fallback |
| Other `.py`, `.cc`, `.c` files | Focused benchmarks, probes and harness tests |
| `docs/` | Measurement procedures and benchmark scope |
| `build/` | Ignored, rebuildable variants and optional dependencies |
| `results/` | Ignored raw evidence; preserve useful baselines outside Git |

Results and builds must never be committed. `make profile-clean` removes only
`build/`; move or remove unwanted results explicitly. Keep historical investigations outside the checkout. Publish the benchmark
procedures rather than private measurement diaries.

See the [benchmarking guide](docs/benchmarking.md),
[conversation-screen benchmark](docs/conversation-screen.md), and
[release reliability gate](../docs/reliability.md).
Optional tools are documented per target in the guide and are not installed
by Make. Slim/LTO experiments have separate dependencies and isolated builds.

Source archives record revision `unknown` and unknown Git dirtiness, rather than
claiming a parent repository's revision or failing the benchmark. Variant builds
use the same generated Configurer, documentation and version headers as normal
builds. Optional instrumentation remains confined to profiling targets.
