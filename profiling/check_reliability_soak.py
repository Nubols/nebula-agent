#!/usr/bin/env python3
"""Verify bounded repeated-workload RSS/thread retention; never claims an unlimited soak."""
import json
from pathlib import Path
import statistics
import sys

def check(paths):
    modes = set()
    for path in paths:
        doc = json.loads((Path(path)/"summary.json").read_text())
        rows = doc["scenarios"]
        assert len(rows) >= 4, "need two repeats of small and large tool workloads"
        observed = set()
        for row in rows:
            assert row["rounds"] >= 20 and len(row["cycles"]) >= 6, "soak workload is too short"
            assert row["tool_mode"] == "mixed" and row["reply_bytes"] >= 2048, "need real Bash/read calls and streamed Markdown"
            assert not row["sampler_errors"], row["sampler_errors"]
            modes.add(row["mode"]); observed.add((row["scenario"],row["repeat"]))
            warm = row["cycles"][2:]  # Exclude two allocator/catalog warm-up cycles.
            rss = [cycle["after_release"]["status"]["VmRSS"] for cycle in warm]
            threads = [cycle["after_release"]["status"]["Threads"] for cycle in warm]
            xs = list(range(len(rss))); center = statistics.mean(xs)
            slope = sum((x-center)*(y-statistics.mean(rss)) for x,y in zip(xs,rss))/sum((x-center)**2 for x in xs)
            assert max(rss)-min(rss) <= 4096, ("released RSS spread exceeds 4 MiB",row["mode"],rss)
            assert slope <= 512, ("RSS rises more than 0.5 MiB per bounded cycle",row["mode"],rss)
            assert max(threads)-min(threads) <= 2, ("idle thread count grows",threads)
            assert row["peak_rss_kib"] <= 65536, ("fixture peak exceeds 64 MiB",row["peak_rss_kib"])
            print(f"PASS: {row['mode']} {row['scenario']} repeat {row['repeat']}: released RSS {min(rss)/1024:.2f}–{max(rss)/1024:.2f} MiB, slope {slope/1024:.3f} MiB/cycle, threads {min(threads)}–{max(threads)}")
        assert {(s,i) for s in ("small-tools","large-tools") for i in (1,2)} <= observed, "missing scenario/repeat"
    assert modes == {"tui","http"}, "both real PTY and HTTP modes must be measured"
    print("PASS: bounded TUI/HTTP soak; thresholds detect retention at this workload scale, not every possible leak")

if __name__ == "__main__":
    assert len(sys.argv) == 3, "usage: check_reliability_soak.py TUI_RESULTS HTTP_RESULTS"
    check(sys.argv[1:])
