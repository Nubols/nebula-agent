#!/usr/bin/env python3
import json
import os
import pathlib
import sys
import time


VERSION = sys.argv[1] if len(sys.argv) > 1 else "unknown"


def respond(request, result):
    if "id" not in request:
        return
    print(json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}),
          flush=True)


for line in sys.stdin:
    try:
        request = json.loads(line)
    except json.JSONDecodeError:
        continue

    method = request.get("method", "")
    if method == "initialize":
        respond(request, {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "serverInfo": {"name": "fixture", "version": VERSION},
        })
    elif method == "tools/list":
        respond(request, {"tools": [{
            "name": "probe",
            "description": f"fixture {VERSION}",
            "inputSchema": {"type": "object"},
        }]})
    elif method == "tools/call":
        arguments = request.get("params", {}).get("arguments", {})
        if arguments.get("disconnect"):
            os._exit(17)
        if arguments.get("rpc_error"):
            print(json.dumps({"jsonrpc": "2.0", "id": request["id"],
                              "error": {"code": -32000, "message": "fixture failure"}}),
                  flush=True)
            continue
        signal_path = arguments.get("signal_path")
        if signal_path:
            pathlib.Path(signal_path).write_text("started", encoding="utf-8")
        delay_ms = arguments.get("delay_ms", 0)
        if delay_ms:
            time.sleep(delay_ms / 1000.0)
        respond(request, {"content": [{"type": "text", "text": VERSION}]})
