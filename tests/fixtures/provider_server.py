# ── Mock server ───────────────────────────────────────────────────────────────
# Offline testing backend. Use this when you don't want to hit a real LLM API.
#
# To use:
#   python3 server.py          (starts on :8000)
#
# In ~/.nubols/config.json leave "provider" unset (or set to "mock"):
#   { "url": "http://localhost:8000/agent" }
#
# To use the real NVIDIA / OpenAI backend instead, set in config.json:
#   {
#     "provider": "nvidia",
#     "url":      "https://integrate.api.nvidia.com/v1/chat/completions",
#     "model":    "deepseek-ai/deepseek-v4-flash",
#     "api_key":  "$NVIDIA_API_KEY"
#   }
# ─────────────────────────────────────────────────────────────────────────────

from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
import time
import textwrap

VERBOSE = True  # set to False to suppress request dumps
PORT = int(os.environ.get("NUBOLS_TEST_PORT", "8000"))

RESET  = "\033[0m"
BOLD   = "\033[1m"
DIM    = "\033[2m"
CYAN   = "\033[36m"
YELLOW = "\033[33m"
GREEN  = "\033[32m"
BLUE   = "\033[34m"
GRAY   = "\033[90m"


def _divider(char="─", width=72):
    return GRAY + char * width + RESET


def _wrap(text, width=70, indent="  "):
    lines = text.splitlines()
    out = []
    for line in lines:
        if len(line) <= width:
            out.append(indent + line)
        else:
            out.extend(
                indent + l
                for l in textwrap.wrap(line, width, subsequent_indent=indent + "  ")
            )
    return "\n".join(out)


def dump_request(request):
    system   = request.get("system", "")
    messages = request.get("messages", [])
    tools    = request.get("tools", [])

    print(_divider("═"))
    print(BOLD + CYAN + "  INCOMING REQUEST" + RESET)
    print(_divider("═"))

    # ── System prompt ──
    print(BOLD + YELLOW + "\n  SYSTEM PROMPT" + RESET)
    print(_divider())
    if system:
        # The hard prompt (tool protocol + tool list) is auto-generated and
        # noisy — only show the soft/instructions part after the "---" separator.
        sep = "\n---\n"
        if sep in system:
            soft = system.split(sep, 1)[1].strip()
            print(GRAY + "  [hard prompt omitted]" + RESET)
            if soft:
                print(_wrap(soft))
            else:
                print(GRAY + "  (no instructions set)" + RESET)
        else:
            print(GRAY + "  [hard prompt only — no instructions set]" + RESET)
    else:
        print(GRAY + "  (none)" + RESET)

    # ── Messages ──
    print(BOLD + YELLOW + "\n  CONVERSATION  " + GRAY + f"({len(messages)} messages)" + RESET)
    print(_divider())
    role_colors = {
        "user":        GREEN,
        "assistant":   BLUE,
        "tool_use":    CYAN,
        "tool_result": YELLOW,
    }
    for i, msg in enumerate(messages):
        role    = msg.get("role", "?")
        content = msg.get("content", "")
        color   = role_colors.get(role, RESET)

        header = f"  [{i+1}] {color}{role.upper()}{RESET}"

        if role == "tool_use":
            name = msg.get("name", "?")
            args = msg.get("args", {})
            header += f"  {DIM}→ {name}{RESET}"
            print(header)
            print(_wrap(json.dumps(args, indent=2)))
        elif role == "tool_result":
            name   = msg.get("name", "?")
            result = msg.get("result", {})
            header += f"  {DIM}← {name}{RESET}"
            print(header)
            print(_wrap(json.dumps(result, indent=2)))
        else:
            print(header)
            print(_wrap(str(content)))

    # ── Tools ──
    if tools:
        print(BOLD + YELLOW + f"\n  TOOLS  " + GRAY + f"({len(tools)} registered)" + RESET)
        print(_divider())
        for t in tools:
            name = t.get("name", "?")
            desc = t.get("description", "")
            print(f"  {CYAN}{name}{RESET}  {DIM}{desc}{RESET}")

    print()
    print(_divider("═"))
    print()


# ── SSE helpers ──────────────────────────────────────────────────────────────

def sse(wfile, type_, **fields):
    """Write one SSE data line."""
    payload = json.dumps({"type": type_, **fields})
    line = f"data: {payload}\n\n"
    wfile.write(line.encode("utf-8"))
    wfile.flush()


def sse_done(wfile):
    wfile.write(b"data: [DONE]\n\n")
    wfile.flush()


def sse_text(wfile, text, delay=0.015):
    """Stream text word-by-word so the client sees incremental output."""
    words = text.split(" ")
    for i, word in enumerate(words):
        chunk = word if i == len(words) - 1 else word + " "
        sse(wfile, "text", content=chunk)
        time.sleep(delay)


# ── Tool result renderers ─────────────────────────────────────────────────────

def stream_json(wfile, data, delay=0.008):
    """Stream pretty-printed JSON line by line."""
    for line in json.dumps(data, indent=2).splitlines():
        sse(wfile, "text", content=line + "\n")
        time.sleep(delay)


# ── Mock response logic ───────────────────────────────────────────────────────

def mock_response(wfile, messages):
    """Write SSE events directly to wfile based on the conversation."""
    last = messages[-1] if messages else {}

    if last.get("role") == "tool_result":
        name   = last.get("name", "?")
        result = last.get("result", {})

        # The MCP layer wraps the server output in {"output": "<json string>"}.
        # Parse it back into a real object so we can format it properly.
        raw_output = result.get("output", "")
        try:
            data = json.loads(raw_output) if isinstance(raw_output, str) else raw_output
        except (json.JSONDecodeError, TypeError):
            data = raw_output

        stream_json(wfile, data)
        sse_done(wfile)
        return

    content   = last.get("content", "")
    user_text = content.lower()

    if "malformed" in user_text:
        wfile.write(b"data: {not-json}\n\n")
        wfile.flush()
        sse_done(wfile)
        return

    if "slow" in user_text:
        sse_text(wfile, "slow response for timing tests", delay=0.15)
        sse_done(wfile)
        return

    # ── Event hook ───────────────────────────────────────────────────────────
    if content.startswith("[Event:"):
        # Extract source and body from "[Event: source]\nbody"
        lines  = content.split("\n", 2)
        source = lines[0]          # e.g. "[Event: webhook:/webhook/github]"
        body   = lines[1] if len(lines) > 1 else ""
        sse(wfile, "thinking", content=f"Received automated event — {source}. Processing: {body!r}")
        sse_text(wfile, f"I received an event: {source}. {body}")
        sse_done(wfile)
        return

    if "markdown" in user_text or "format" in user_text:
        body = (
            "## Results\n\n"
            "Here is a **bold statement** and some *italic text*.\n\n"
            "Use `print()` for output.\n\n"
            "```python\n"
            "def greet(name):\n"
            "    return f'Hello, {name}!'\n"
            "\n"
            "print(greet('world'))\n"
            "```\n\n"
            "### Notes\n\n"
            "* Works on **Python 3.8+**\n"
            "* The `name` parameter is *required*"
        )
        sse_text(wfile, body)
        sse_done(wfile)
        return

    if "think" in user_text:
        sse(wfile, "thinking", content="The user wants to see thinking output. I'll reply with a short demo.")
        sse_text(wfile, "Here is a response that followed some internal reasoning.")
        sse_done(wfile)
        return

    if "unsafe" in user_text:
        sse(wfile, "thinking", content="The user asked for an unsafe command. I'll call bash with rm.")
        sse(wfile, "tool", name="bash", args={"cmd": "rm -rf /tmp/nebula_test"})
        sse_done(wfile)
        return

    if "bash" in user_text or "shell" in user_text:
        sse(wfile, "tool", name="bash", args={"cmd": "echo hello from bash"})
        sse_done(wfile)
        return

    if "add" in user_text:
        sse(wfile, "tool", name="add", args={"a": 5, "b": 7})
        sse_done(wfile)
        return

    if "unknown" in user_text:
        sse(wfile, "tool", name="does_not_exist", args={})
        sse_done(wfile)
        return

    if "error" in user_text:
        sse(wfile, "error", message="something went wrong on the server side")
        sse_done(wfile)
        return

    # ── GitHub MCP ───────────────────────────────────────────────────────────

    if "search" in user_text and ("repo" in user_text or "github" in user_text):
        # Strip conversational prefixes to extract just the search query.
        import re
        query = re.sub(
            r"(?i)^(search\s+)?(github\s+)?(repos?|repositories)(\s+for)?\s*",
            "", content
        ).strip() or content
        sse(wfile, "thinking", content=f"I'll search GitHub repositories using the MCP tool with query: {query!r}")
        sse(wfile, "tool", name="mcp:github/search_repositories",
            args={"query": query, "minimal_output": True, "perPage": 10})
        sse_done(wfile)
        return

    # ── MCP tool demos ────────────────────────────────────────────────────────
    # The tool name sent here must exactly match what load_mcp_servers()
    # registered: "mcp:<server_name>/<tool_name>".
    # The runner looks it up in tool_registry(), calls the lambda, which
    # sends a tools/call JSON-RPC request to the spawned MCP process.

    if "time" in user_text or "date" in user_text:
        sse(wfile, "thinking", content="I'll use the MCP example server to get the current time.")
        sse(wfile, "tool", name="mcp:example/get_time", args={})
        sse_done(wfile)
        return

    if "mcp echo" in user_text:
        sse(wfile, "tool", name="mcp:example/echo",
            args={"message": "hello from the MCP example server"})
        sse_done(wfile)
        return

    if "env" in user_text:
        sse(wfile, "tool", name="mcp:example/env_var", args={"name": "HOME"})
        sse_done(wfile)
        return

    sse_text(
        wfile,
        f"You said: '{last.get('content', '')}'. "
        "Try: 'bash', 'add', 'unsafe', 'unknown', 'markdown', 'think', 'error', "
        "'time', 'mcp echo', or 'env'."
    )
    sse_done(wfile)


class Handler(BaseHTTPRequestHandler):

    def do_POST(self):
        length  = int(self.headers["Content-Length"])
        request = json.loads(self.rfile.read(length).decode("utf-8"))

        if VERBOSE:
            dump_request(request)

        messages = request.get("messages", [])

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()

        mock_response(self.wfile, messages)

    def log_message(self, fmt, *args):
        pass  # suppress per-request logs


if __name__ == "__main__":
    print(f"Mock server on http://localhost:{PORT}  (Ctrl+C to stop)")
    HTTPServer(("0.0.0.0", PORT), Handler).serve_forever()
