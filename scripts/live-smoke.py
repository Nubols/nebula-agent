#!/usr/bin/env python3
"""Live provider smoke test: one text turn and one tool turn per provider.

Unlike `make test`, this talks to the real services with your own credentials
and can cost a few cents. It only runs providers that `nubols --doctor` reports
as ready, so a provider you have not set up is skipped, not failed.

Usage:
  scripts/live-smoke.py [./nubols]                  # every ready provider
  NUBOLS_SMOKE_PROVIDERS=ollama,openrouter scripts/live-smoke.py
  NUBOLS_SMOKE_OPENROUTER_MODEL=openai/gpt-5.5-mini scripts/live-smoke.py

Each provider's model is NUBOLS_SMOKE_<PROVIDER>_MODEL when set, else the
cheapest-looking model the provider lists (mini, haiku, flash, small…), else
its first model. A cloud provider (Azure, Vertex, Bedrock) needs its model set
this way because those services do not list models.

Turns run in a temporary workspace with your normal Nubols directory, so saved
sign-ins are used as they are (never copied). The batch chats the test creates
are deleted afterwards. Exit status is 1 when any provider fails.
"""
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
BINARY = str(Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "nubols").resolve())
# Doctor check name -> provider ID.
DOCTOR_NAMES = {
    "ChatGPT plan": "openai-chatgpt",
    "Claude Code": "claude-agent",
    "OpenCode Go": "opencode-go",
    "OpenRouter": "openrouter",
    "Ollama": "ollama",
    "Azure OpenAI": "azure",
    "Vertex AI": "google-vertex",
    "Amazon Bedrock": "amazon-bedrock",
}
CHEAP = re.compile(r"mini|haiku|flash|small|nano|lite|3b|1b|7b|8b", re.I)
TIMEOUT = int(os.environ.get("NUBOLS_SMOKE_TIMEOUT", "180"))


def ready_providers():
    proc = subprocess.run([BINARY, "--doctor", "--output", "json"], text=True, capture_output=True, timeout=60)
    report = json.loads(proc.stdout)
    ready = [DOCTOR_NAMES[c["name"]] for c in report["checks"]
             if c["section"] == "Providers" and c["name"] in DOCTOR_NAMES and c["status"] == "ok"]
    wanted = [p.strip() for p in os.environ.get("NUBOLS_SMOKE_PROVIDERS", "").split(",") if p.strip()]
    if wanted:
        missing = [p for p in wanted if p not in ready]
        for provider in missing:
            print(f"skip  {provider}: not ready according to nubols --doctor")
        ready = [p for p in ready if p in wanted]
    return ready


def listed_models(workspace):
    """Model slugs per provider from a short-lived local `nubols --serve`."""
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    token = secrets.token_hex(16)
    env = {**os.environ, "NUBOLS_HTTP_TOKEN": token, "NUBOLS_HTTP_PORT": str(port), "NUBOLS_HTTP_BIND": "127.0.0.1"}
    process = subprocess.Popen([BINARY, "--serve", "--workspace", workspace], env=env,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        def get(path):
            request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", headers={"Authorization": f"Bearer {token}"})
            with urllib.request.urlopen(request, timeout=60) as response:
                return json.load(response)
        for _ in range(200):
            try:
                get("/health/ready")
                break
            except OSError:
                time.sleep(0.05)
        by_provider = {}
        for model in get("/models").get("models", []):
            by_provider.setdefault(model.get("provider", ""), []).append(model["slug"])
        return by_provider
    finally:
        process.terminate()
        process.wait(timeout=10)


def choose_model(provider, listed):
    override = os.environ.get(f"NUBOLS_SMOKE_{provider.upper().replace('-', '_')}_MODEL")
    if override:
        return override if override.startswith(provider + "/") else f"{provider}/{override}"
    models = listed.get(provider, [])
    cheap = [m for m in models if CHEAP.search(m)]
    return (cheap or models or [None])[0]


def run_turn(workspace, prompt):
    proc = subprocess.run([BINARY, "--batch", prompt, "--agent", "smoke", "--output", "jsonl",
                           "--max-requests", "6", "--timeout", str(TIMEOUT), "--workspace", workspace],
                          cwd=workspace, text=True, capture_output=True, timeout=TIMEOUT + 30)
    events = [json.loads(line) for line in proc.stdout.splitlines() if line.startswith("{")]
    result = next((e for e in events if e.get("type") == "result"), {})
    text = "".join(e.get("text", "") for e in events if e.get("type") == "text_delta")
    tools = [e for e in events if e.get("type") == "tool_result"]
    errors = [e.get("message", "") for e in events if e.get("type") == "error"]
    session = next((e.get("session_path") for e in events if e.get("type") == "session"), None)
    return proc.returncode, text, tools, errors, result, session, proc.stderr


def money(value):
    return f"${value:.4f}" if isinstance(value, (int, float)) else "-"


def main():
    providers = ready_providers()
    if not providers:
        print("No provider is ready; run nubols --doctor to see why.")
        return 0
    workspace = Path(tempfile.mkdtemp(prefix="nubols-live-smoke-"))
    sessions, rows, failed = [], [], False
    try:
        listed = listed_models(str(workspace))
        for provider in providers:
            model = choose_model(provider, listed)
            if not model:
                print(f"skip  {provider}: lists no models; set NUBOLS_SMOKE_{provider.upper().replace('-', '_')}_MODEL")
                continue
            agents = workspace / ".nubols" / "agents"
            agents.mkdir(parents=True, exist_ok=True)
            (agents / "smoke.md").write_text(
                f"---\nname: smoke\nmodel: {model}\ntools:\n  read_file: allow\n---\n"
                "You are a test harness. Follow the user's instructions exactly and keep replies short.\n")
            token = "NUBOLS-" + secrets.token_hex(4).upper()
            (workspace / "token.txt").write_text(token + "\n")
            started = time.monotonic()
            problems = []

            code, text, _, errors, _, session, stderr = run_turn(str(workspace), "Reply with exactly the word READY and nothing else.")
            sessions.append(session)
            limit = next((e for e in errors if re.search(r"usage.?limit|rate.?limit|quota|insufficient_quota", e, re.I)), None)
            if limit:
                print(f"skip  {provider}: {model}: the account reports a usage limit; try again later")
                print(f"      {limit[:200]}")
                continue
            if code != 0 or "READY" not in text.upper():
                problems.append(f"text turn: exit {code}, reply {text.strip()[:80]!r} {'; '.join(errors)[:200]}")

            code, text, tools, errors, result, session, stderr = run_turn(
                str(workspace), "Use the read_file tool to read token.txt, then reply with only the file's contents.")
            sessions.append(session)
            if not any(t.get("name") == "read_file" for t in tools):
                problems.append("tool turn: read_file was never called")
            if token not in text:
                problems.append(f"tool turn: reply {text.strip()[:80]!r} lacks the token {'; '.join(errors)[:200]}")
            usage = result.get("usage", {}) if isinstance(result, dict) else {}
            tokens = usage.get("tokens", 0)
            if code == 0 and not tokens:
                problems.append("no token usage was reported")
            seconds = time.monotonic() - started
            status = "FAIL" if problems else "ok"
            failed |= bool(problems)
            cost = ("subscription" if usage.get("subscription_requests") and not usage.get("priced_requests")
                    else money(usage.get("estimated_api_cost")))
            rows.append((status, provider, model, f"{seconds:.1f}s", str(tokens), cost))
            print(f"{status:4}  {provider}: {model}")
            for problem in problems:
                print(f"      {problem}")
            if problems and stderr.strip():
                print("      stderr: " + stderr.strip().splitlines()[-1][:200])
    finally:
        for session in sessions:
            if session:
                Path(session).unlink(missing_ok=True)
        shutil.rmtree(workspace, ignore_errors=True)
    if rows:
        print()
        widths = [max(len(r[i]) for r in rows + [("Result", "Provider", "Model", "Time", "Tokens", "Cost")]) for i in range(6)]
        for row in [("Result", "Provider", "Model", "Time", "Tokens", "Cost")] + rows:
            print("  ".join(cell.ljust(width) for cell, width in zip(row, widths)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
