#!/usr/bin/env python3
"""Run Nebula batch on three local coding tasks and save reproducible evidence."""
import argparse
from collections import Counter
import hashlib
import http.client
import json
import os
from pathlib import Path
import platform
import re
import shutil
import signal
import subprocess
import tempfile
import time

from tasks import FIXTURES, TASKS, grade

PROFILE = """---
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


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n")


def ollama(port, path, body=None):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    try:
        connection.request("GET" if body is None else "POST", path,
                           body=None if body is None else json.dumps(body),
                           headers={"Content-Type": "application/json"})
        response = connection.getresponse()
        if response.status != 200:
            raise ValueError(f"Ollama {path} returned HTTP {response.status}")
        return json.load(response)
    finally:
        connection.close()


def provider_identity(args):
    tags = ollama(args.port, "/api/tags")["models"]
    item = next((tag for tag in tags if tag["name"] == args.model), None)
    if (not item or item.get("digest") != args.model_digest or item.get("remote_host")
            or item.get("remote_model") or item.get("size", 0) <= 0):
        raise ValueError("local Ollama model is missing or its digest does not match")
    detail = ollama(args.port, "/api/show", {"model": args.model})
    if "tools" not in detail.get("capabilities", []):
        raise ValueError("the pinned model does not advertise tool support")
    return {"server_version": ollama(args.port, "/api/version")["version"],
            "model": args.model, "model_digest": args.model_digest,
            "parameters": detail.get("parameters"), "details": item["details"]}


def parsed_events(path):
    return [json.loads(line) for line in path.read_text().splitlines() if line]


def task_run(args, name, out):
    out.mkdir()
    with tempfile.TemporaryDirectory(prefix="nebula-coding-") as temporary:
        root = Path(temporary)
        workspace, state, home = (root / part for part in ("workspace", "state", "home"))
        shutil.copytree(FIXTURES / name, workspace)
        home.mkdir()
        (state / "agents").mkdir(parents=True)
        (state / "agents/coding-benchmark.md").write_text(PROFILE)
        config = {
            "provider": "openai", "protocol": "openai_chat_completions",
            "model": args.model, "api_key": "ollama",
            "url": f"http://127.0.0.1:{args.port}/v1/chat/completions",
            "temperature": 0, "max_tokens": 2048, "context_limit": 8192,
            "auto_summarize": False,
        }
        write_json(state / "config.json", config)
        prompt = TASKS[name][1]
        if args.prompt_suffix:
            prompt += "\n\n" + args.prompt_suffix
        (out / "prompt.txt").write_text(prompt + "\n")
        env = {"HOME": str(home), "PATH": os.defpath, "LC_ALL": "C.UTF-8",
               "PYTHONDONTWRITEBYTECODE": "1"}
        command = ["/usr/bin/time", "-f", "%M", "-o", str(out / "rss-kib.txt"),
                   str(args.binary), "--workspace", str(workspace), "--nebula-dir", str(state),
                   "--agent", "coding-benchmark", "--security", "sandbox", "--yes", "--debug",
                   "--timeout", str(args.timeout), "--max-requests", str(args.max_requests),
                   "--batch", prompt, "--output", "jsonl"]
        start = time.monotonic()
        events_file = out / "events.jsonl"
        timed_out = False
        with events_file.open("w") as stdout, (out / "stderr.log").open("w") as stderr:
            process = subprocess.Popen(command, cwd=workspace, env=env, stdin=subprocess.DEVNULL,
                                       stdout=stdout, stderr=stderr, start_new_session=True)
            try:
                process.wait(timeout=args.timeout + 20)
            except subprocess.TimeoutExpired:
                timed_out = True
            finally:
                if process.poll() is None:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait()
        elapsed = time.monotonic() - start
        debug_log = state / "nebula-debug.log"
        if debug_log.is_file():
            shutil.copyfile(debug_log, out / "debug.jsonl")
        try:
            events = parsed_events(events_file)
            final = events[-1] if events else {}
            if (final.get("type") != "result" or final.get("exit_code") != process.returncode
                    or any(event.get("schema_version") != 1 or event.get("sequence") != sequence
                           for sequence, event in enumerate(events, 1))):
                raise ValueError("batch output is missing a valid final result")
        except ValueError as error:
            final, events = {"status": "invalid_evidence", "reason": str(error)}, []
        # Keep the final source evidence on failures as well as passes.
        shutil.copytree(workspace, out / "workspace", symlinks=True)
        grading = grade(name, workspace, out / "grader.log")
        calls = Counter(event.get("name", "unknown") for event in events if event.get("type") == "tool_call")
        retries = None
        if debug_log.is_file():
            retries = sum(entry.get("event") == "provider.request.retry"
                          for entry in parsed_events(debug_log))
        rss_path = out / "rss-kib.txt"
        rss = rss_path.read_text().splitlines() if rss_path.is_file() else []
        return {
            "task": name, "passed": grading["passed"] and final.get("status") == "completed" and not timed_out,
            "grader": grading, "status": final.get("status"), "reason": final.get("reason"),
            "exit_code": process.returncode, "runner_timeout": timed_out,
            "wall_seconds": round(elapsed, 3), "peak_job_rss_kib": int(rss[-1]) if rss and rss[-1].isdigit() else None,
            "tool_calls": dict(calls), "tool_errors": len(final.get("tool_errors", [])),
            "provider_retries": retries, "usage": final.get("usage", {}),
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--model", required=True, help="local Ollama tag, including its version")
    parser.add_argument("--model-digest", required=True, help="full digest from Ollama /api/tags")
    parser.add_argument("--port", type=int, default=11434)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--max-requests", type=int, default=16)
    parser.add_argument("--task", choices=TASKS, action="append", help="defaults to all tasks")
    parser.add_argument("--prompt-suffix", default="", help="optional model-specific instruction")
    args = parser.parse_args()
    if (not re.fullmatch(r"[a-f0-9]{64}", args.model_digest) or args.timeout < 1
            or args.max_requests < 1 or not 1 <= args.port <= 65535):
        parser.error("provide a full model hash, a valid port, and positive limits")
    args.binary = args.binary.resolve(strict=True)
    args.output = args.output.resolve()
    tasks = list(dict.fromkeys(args.task or TASKS))
    provider = provider_identity(args)
    args.output.mkdir(mode=0o700)
    suite = Path(__file__).resolve().parent
    inputs = [suite / "run.py", suite / "tasks.py", *sorted(FIXTURES.rglob("*"))]
    metadata = {
        "schema": 1, "provider": provider,
        "agent": json.loads(subprocess.check_output([args.binary, "--version"], timeout=10)),
        "agent_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "suite_files": {str(path.relative_to(suite)): hashlib.sha256(path.read_bytes()).hexdigest()
                        for path in inputs if path.is_file()},
        "host": {"kernel": platform.release(), "architecture": platform.machine()},
        "limits": {"seconds": args.timeout, "requests": args.max_requests, "output_tokens": 2048,
                   "context_tokens": 8192, "temperature": 0},
        "prompt_suffix": args.prompt_suffix, "tasks": tasks,
    }
    write_json(args.output / "metadata.json", metadata)
    results = []
    for name in tasks:
        print(f"Running {name}", flush=True)
        out = args.output / name
        result = task_run(args, name, out)
        write_json(out / "result.json", result)
        results.append(result)
        print(f"{name}: {'PASS' if result['passed'] else 'FAIL'} ({result['wall_seconds']:.1f}s)", flush=True)
    final_provider = provider_identity(args)
    unchanged_model = final_provider["server_version"] == provider["server_version"]
    summary = {"model_verified_after_run": unchanged_model,
               "passed": sum(result["passed"] for result in results), "total": len(tasks),
               "results": results}
    write_json(args.output / "summary.json", summary)
    return 0 if unchanged_model and summary["passed"] == summary["total"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
