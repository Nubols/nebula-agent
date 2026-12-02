#!/usr/bin/env python3
"""Regression eval: the graded coding tasks on any provider and model.

run.py pins one local Ollama model for reproducible benchmarks. This runner
uses any model you can already use in Nubols (`provider/model`, as in /models)
with your saved sign-ins, repeats each task, and scores success rate, time,
tokens and cost. Compare against a saved run to catch regressions before a
release:

  profiling/coding_tasks/eval.py --model claude-agent/claude-haiku-5-5 --output eval-new
  profiling/coding_tasks/eval.py --model claude-agent/claude-haiku-5-5 --output eval-new \\
      --baseline eval-old/summary.json

Each attempt runs in a fresh temporary copy of the task's fixture with the
sandbox security mode and an explicit tool profile; your Nubols directory is
used only for sign-ins, and the batch chats the eval creates are deleted. A
task regresses when its success rate drops by more than --tolerance from the
baseline; the exit status is then 1. Using API keys costs money: --max-cost
caps each attempt.
"""
import argparse
import json
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

from tasks import FIXTURES, TASKS, grade

PROFILE = """---
name: coding-eval
model: {model}
tools:
  list_files: allow
  search_files: allow
  read_file: allow
  edit_file: allow
  bash: allow
---
Complete the coding task in the supplied workspace. Use only the workspace and
local build or test commands. Do not contact external services. Verify the
result and summarize the change.
"""


def attempt(args, name):
    with tempfile.TemporaryDirectory(prefix="nubols-eval-") as temporary:
        workspace = Path(temporary) / "workspace"
        shutil.copytree(FIXTURES / name, workspace)
        # The profile is a project agent file; it is removed before grading.
        agents = workspace / ".nubols" / "agents"
        agents.mkdir(parents=True)
        (agents / "coding-eval.md").write_text(PROFILE.format(model=args.model))
        command = [str(args.binary), "--workspace", str(workspace), "--agent", "coding-eval",
                   "--security", "sandbox", "--yes", "--timeout", str(args.timeout),
                   "--max-requests", str(args.max_requests), "--batch", TASKS[name][1], "--output", "json"]
        if args.max_cost:
            command += ["--max-cost", str(args.max_cost)]
        start = time.monotonic()
        try:
            proc = subprocess.run(command, cwd=workspace, text=True, capture_output=True,
                                  timeout=args.timeout + 30, stdin=subprocess.DEVNULL)
            output = proc.stdout
        except subprocess.TimeoutExpired:
            output = ""
        elapsed = time.monotonic() - start
        try:
            result = json.loads(output)
        except ValueError:
            result = {"status": "invalid_output"}
        if result.get("session_path"):
            Path(result["session_path"]).unlink(missing_ok=True)
        shutil.rmtree(workspace / ".nubols", ignore_errors=True)
        with tempfile.NamedTemporaryFile("w+", suffix=".log") as log:
            graded = grade(name, workspace, Path(log.name))
        usage = result.get("usage", {})
        return {
            "passed": bool(graded["passed"] and result.get("status") == "completed"),
            "status": result.get("status"), "reason": result.get("reason") or graded.get("error", ""),
            "seconds": round(elapsed, 1), "requests": usage.get("requests", 0), "tokens": usage.get("tokens", 0),
            "cost": usage.get("estimated_api_cost", 0.0), "tool_errors": len(result.get("tool_errors", [])),
        }


def summarize(name, attempts):
    passed = sum(a["passed"] for a in attempts)
    return {
        "task": name, "attempts": len(attempts), "passed": passed, "success_rate": passed / len(attempts),
        "median_seconds": statistics.median(a["seconds"] for a in attempts),
        "median_tokens": statistics.median(a["tokens"] for a in attempts),
        "total_cost": round(sum(a["cost"] for a in attempts), 6),
        "failures": sorted({a["reason"][:160] for a in attempts if not a["passed"] and a["reason"]}),
        "runs": attempts,
    }


def compare(summary, baseline, tolerance):
    """Rows of (task, before, after, verdict) and whether anything regressed."""
    before = {task["task"]: task for task in baseline.get("tasks", [])}
    rows, regressed = [], False
    for task in summary["tasks"]:
        old = before.get(task["task"])
        if not old:
            rows.append((task["task"], "-", f"{task['success_rate']:.0%}", "new"))
            continue
        drop = old["success_rate"] - task["success_rate"]
        verdict = "regressed" if drop > tolerance else "improved" if drop < -tolerance else "same"
        regressed |= verdict == "regressed"
        token_change = (task["median_tokens"] - old["median_tokens"]) / max(1, old["median_tokens"])
        rows.append((task["task"], f"{old['success_rate']:.0%}", f"{task['success_rate']:.0%}",
                     f"{verdict}, tokens {token_change:+.0%}"))
    return rows, regressed


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--model", required=True, help="provider/model, as listed by /models")
    parser.add_argument("--binary", type=Path, default=Path(__file__).resolve().parents[2] / "nubols")
    parser.add_argument("--output", type=Path, required=True, help="new directory for summary.json")
    parser.add_argument("--repeat", type=int, default=3, help="attempts per task (default 3)")
    parser.add_argument("--task", choices=TASKS, action="append", help="defaults to all tasks")
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--max-requests", type=int, default=24)
    parser.add_argument("--max-cost", type=float, default=1.0, help="dollar cap per attempt (default 1.00)")
    parser.add_argument("--baseline", type=Path, help="earlier summary.json to compare against")
    parser.add_argument("--tolerance", type=float, default=0.34, help="allowed success-rate drop (default 0.34)")
    args = parser.parse_args()
    if "/" not in args.model or args.repeat < 1:
        parser.error("--model must be provider/model and --repeat positive")
    args.binary = args.binary.resolve(strict=True)
    args.output.mkdir(parents=True)
    version = json.loads(subprocess.check_output([args.binary, "--version"], timeout=10))
    tasks = []
    for name in dict.fromkeys(args.task or TASKS):
        attempts = []
        for index in range(args.repeat):
            result = attempt(args, name)
            attempts.append(result)
            print(f"{name} {index + 1}/{args.repeat}: {'PASS' if result['passed'] else 'FAIL'} "
                  f"{result['seconds']}s {result['tokens']} tokens"
                  + ("" if result["passed"] else f" ({result['reason'][:100]})"), flush=True)
        tasks.append(summarize(name, attempts))
    summary = {"schema": 1, "model": args.model, "agent": version, "repeat": args.repeat,
               "created_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "tasks": tasks,
               "success_rate": sum(t["passed"] for t in tasks) / sum(t["attempts"] for t in tasks)}
    (args.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print()
    for task in tasks:
        print(f"{task['task']:14} {task['passed']}/{task['attempts']}  median {task['median_seconds']}s, "
              f"{task['median_tokens']:.0f} tokens, ${task['total_cost']:.4f}")
    print(f"Overall {summary['success_rate']:.0%} on {args.model}; summary in {args.output / 'summary.json'}")
    if args.baseline:
        rows, regressed = compare(summary, json.loads(args.baseline.read_text()), args.tolerance)
        print("\nAgainst " + str(args.baseline))
        for row in rows:
            print(f"  {row[0]:14} {row[1]:>5} -> {row[2]:>5}  {row[3]}")
        return 1 if regressed else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
