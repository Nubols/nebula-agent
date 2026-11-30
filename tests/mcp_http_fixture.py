#!/usr/bin/env python3
"""Local MCP HTTP server for transport-disconnect tests."""
import http.server
import json
from pathlib import Path
import socket
import sys
class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_): pass
    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        method = request.get("method")
        if method == "tools/call" and request.get("params",{}).get("arguments",{}).get("disconnect"):
            self.connection.shutdown(socket.SHUT_RDWR); self.connection.close(); return
        if method == "initialize": result = {"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"fixture","version":"http"}}
        elif method == "tools/list": result = {"tools":[{"name":"probe","description":"HTTP disconnect fixture","inputSchema":{"type":"object"}}]}
        elif method == "tools/call": result = {"content":[{"type":"text","text":"HTTP_OK"}]}
        else: result = {}
        wire = json.dumps({"jsonrpc":"2.0","id":request.get("id"),"result":result}).encode()
        self.send_response(200); self.send_header("Content-Type","application/json"); self.send_header("Content-Length",str(len(wire))); self.end_headers(); self.wfile.write(wire)
server = http.server.ThreadingHTTPServer(("127.0.0.1",0),Handler)
Path(sys.argv[1]).write_text(str(server.server_port))
server.serve_forever()
