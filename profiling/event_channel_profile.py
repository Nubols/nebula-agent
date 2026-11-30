#!/usr/bin/env python3
"""Isolate replay-channel allocations on Linux/glibc; no optional packages."""
import argparse
import datetime
import json
from pathlib import Path
import statistics
import subprocess

ROOT = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--baseline-ref", default="03967fc5437923a31970755e4a7f0890ce454464")
parser.add_argument("--output", type=Path)
parser.add_argument("--cxx", default="g++")
args = parser.parse_args()
output = args.output or ROOT / "profiling/results" / (
    "event-channel-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
output.mkdir(parents=True, exist_ok=False)
baseline = subprocess.check_output(
    ["git", "show", args.baseline_ref + ":include/http/sse_pipe.hpp"], cwd=ROOT, text=True)
(output / "baseline.hpp").write_text(baseline)
for name in ("baseline", "current"):
    command = [args.cxx, "-std=c++17", "-O2", "-I" + str(ROOT / "include"),
        "-I" + str(output), str(ROOT / "profiling/event_channel_bench.cc"),
        "-pthread", "-o", str(output / name)]
    if name == "baseline": command.insert(1, "-DBASELINE_CHANNEL")
    subprocess.run(command, cwd=ROOT, check=True)
runs = {"baseline": [], "current": []}
for repeat in range(3):
    for name in (("baseline", "current") if repeat % 2 == 0 else ("current", "baseline")):
        text = subprocess.check_output([str(output / name)], text=True)
        (output / (name + "-" + str(repeat) + ".txt")).write_text(text)
        phases = {}
        for line in text.splitlines():
            if not line.startswith(("empty ", "active ", "completed_", "drained_", "released ")):
                continue
            parts = line.split()
            phases[parts[0]] = {key: int(value) for key, value in
                (part.split("=") for part in parts[1:])}
        runs[name].append(phases)
summary = {"baseline_ref": args.baseline_ref, "runs": runs, "medians": {}}
for name, items in runs.items():
    summary["medians"][name] = {phase: {metric: statistics.median(
        run[phase][metric] for run in items) for metric in items[0][phase]}
        for phase in items[0]}
(output / "summary.json").write_text(json.dumps(summary, indent=2))
print("Phase                    Baseline heap MiB  Current heap MiB  Difference MiB")
for phase in runs["baseline"][0]:
    old = summary["medians"]["baseline"][phase]["live_heap"]
    new = summary["medians"]["current"][phase]["live_heap"]
    print(f"{phase:24} {old/1048576:17.3f} {new/1048576:17.3f} {(new-old)/1048576:15.3f}")
print("Results:", output)
