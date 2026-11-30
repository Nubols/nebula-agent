"""Deterministic streamed tool work over real TLS. Runs on the test driver only."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import ssl
import threading
import time


def start(cert=None, key=None):
    requests = []

    class Provider(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            requests.append(body)
            prompt = next((m.get('content', '') for m in body['messages'] if m['role'] == 'user'), '')
            count = sum(m['role'] == 'tool' for m in body['messages'])
            steps = [('list_files', {'path': '.'}),
                     ('read_file', {'path': 'task.txt'}),
                     ('search_files', {'pattern': 'BEFORE', 'path': '.'}),
                     ('edit_file', {'path': 'task.txt', 'old_text': 'BEFORE', 'new_text': 'AFTER'}),
                     ('bash', {'cmd': 'test "$(cat task.txt)" = AFTER && printf verified > checked'})]
            if prompt == 'SLOW':
                steps = [('bash', {'cmd': 'echo $$ > shell.pid; sleep 90 & echo $! > child.pid; wait; echo survived > survived'})]
            if prompt == 'SANDBOX_INSIDE':
                steps = [('bash', {'cmd': 'printf inside > inside'})]
            if prompt == 'SANDBOX_OUTSIDE':
                steps = [('bash', {'cmd': 'printf escaped > ../escape'})]
            if prompt == 'READ_OUTSIDE':
                steps = [('read_file', {'path': '../readable'})]
            if prompt in ('COMPAT', 'SLOW', 'SANDBOX_INSIDE', 'SANDBOX_OUTSIDE', 'READ_OUTSIDE') and count < len(steps):
                name, args = steps[count]
                delta = {'tool_calls': [{'index': 0, 'id': f'call-{count}', 'type': 'function',
                         'function': {'name': name, 'arguments': json.dumps(args)}}]}
            else:
                delta = {'content': 'COMPAT_OK'}
            wire = ('data: ' + json.dumps({'choices': [{'delta': delta, 'finish_reason':
                    'tool_calls' if 'tool_calls' in delta else 'stop'}]}) +
                    '\n\ndata: [DONE]\n\n').encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/event-stream')
            self.send_header('Content-Length', str(len(wire)))
            self.end_headers()
            try:
                # Deliberately split SSE/JSON across network writes.
                for start in range(0, len(wire), 31):
                    self.wfile.write(wire[start:start + 31])
                    self.wfile.flush()
                    time.sleep(.001)
            except (BrokenPipeError, ConnectionResetError):
                pass

    server = ThreadingHTTPServer(('127.0.0.1', 0), Provider)
    if cert:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, requests
