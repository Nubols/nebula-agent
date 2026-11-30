#!/usr/bin/env python3
"""Offline SSE provider. Run in a separate process from the measured runtime."""
import argparse
import http.server
import json
import threading
import time


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 256

    def __init__(self, address):
        super().__init__(address, Handler)
        self.lock = threading.Lock()
        self.config = {}
        self.stats = dict(active=0, peak=0, requests=0, completed=0,
                          disconnected=0, titles=0, request_bytes=0, output_bytes=0)


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def json_reply(self, body):
        data = json.dumps(body).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path != '/stats':
            self.send_error(404)
            return
        with self.server.lock:
            self.json_reply(dict(self.server.stats))

    def event(self, body):
        self.wfile.write(('data: ' + json.dumps(body, ensure_ascii=False) + '\n\n').encode())
        self.wfile.flush()

    def do_POST(self):
        raw = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        body = json.loads(raw)
        if self.path == '/configure':
            with self.server.lock:
                if self.server.stats['active']:
                    self.send_error(409, 'provider still active')
                    return
                self.server.config = body
                for key in self.server.stats:
                    self.server.stats[key] = 0
            self.json_reply({'ok': True})
            return
        if self.path != '/agent':
            self.send_error(404)
            return
        title = 'generate short chat names' in body.get('system', '').lower()
        with self.server.lock:
            config = dict(self.server.config)
            if title:
                self.server.stats['titles'] += 1
            else:
                self.server.stats['active'] += 1
                self.server.stats['requests'] += 1
                self.server.stats['request_bytes'] += len(raw)
                self.server.stats['peak'] = max(self.server.stats['peak'], self.server.stats['active'])
        try:
            self.send_response(200)
            self.send_header('Content-Type', 'text/event-stream')
            self.end_headers()
            if title:
                self.event({'type': 'text', 'content': 'Profile Chat'})
            else:
                time.sleep(config.get('hold_seconds', 0.5))
                messages = body.get('messages', [])
                last_user = max((i for i, msg in enumerate(messages) if msg.get('role') == 'user'), default=-1)
                results = sum(msg.get('role') == 'tool_result' for msg in messages[last_user + 1:])
                tools = ['list_files', 'read_file', 'bash'] if config.get('tools') else []
                if results < len(tools):
                    name = tools[results]
                    args = {'list_files': {'path': '.'},
                            'read_file': {'path': 'fixture.txt', 'line_end': 3000},
                            'bash': {'cmd': 'printf profile-tool'}}[name]
                    self.event({'type': 'tool', 'name': name, 'args': args})
                else:
                    size = config.get('reply_bytes', 4096)
                    chunk_size = config.get('chunk_bytes', 1024)
                    emitted = 0
                    while emitted < size:
                        chunk = 'x' * min(chunk_size, size - emitted)
                        self.event({'type': 'text', 'content': chunk})
                        emitted += len(chunk)
                        if config.get('chunk_delay'):
                            time.sleep(config['chunk_delay'])
                    with self.server.lock:
                        self.server.stats['output_bytes'] += emitted
            self.wfile.write(b'data: [DONE]\n\n')
            self.wfile.flush()
            with self.server.lock:
                if not title:
                    self.server.stats['completed'] += 1
        except (BrokenPipeError, ConnectionResetError):
            with self.server.lock:
                self.server.stats['disconnected'] += 1
        finally:
            with self.server.lock:
                if not title:
                    self.server.stats['active'] -= 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--ready-file', required=True)
    args = parser.parse_args()
    server = Server(('127.0.0.1', 0))
    from pathlib import Path
    Path(args.ready_file).write_text(json.dumps({'port': server.server_port}))
    server.serve_forever()


if __name__ == '__main__':
    main()
