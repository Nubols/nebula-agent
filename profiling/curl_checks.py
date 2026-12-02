#!/usr/bin/env python3
"""Offline HTTPS streaming/verification/encoding checks for both curl builds."""
import argparse
import gzip
import http.server
import os
from pathlib import Path
import ssl
import subprocess
import tempfile
import threading
import time

BODY = b'data: {"type":"text","content":"trusted HTTPS streaming"}\n\ndata: [DONE]\n\n'


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *_):
        pass

    def do_GET(self):
        if self.path == '/redirect':
            self.send_response(302)
            self.send_header('Location', '/stream')
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        if self.path == '/auth' and self.headers.get('Authorization') != 'Basic dXNlcjpwYXNz':
            self.send_response(401)
            self.send_header('WWW-Authenticate', 'Basic realm="fixture"')
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        payload = gzip.compress(BODY) if self.path == '/gzip' else BODY
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        if self.path == '/gzip':
            self.send_header('Content-Encoding', 'gzip')
        self.send_header('Transfer-Encoding', 'chunked')
        self.end_headers()
        for offset in range(0, len(payload), 11):
            chunk = payload[offset:offset + 11]
            self.wfile.write(f'{len(chunk):x}\r\n'.encode() + chunk + b'\r\n')
            self.wfile.flush()
            time.sleep(.01)
        self.wfile.write(b'0\r\n\r\n')
        self.wfile.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', action='append', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='nubols-curl-tls-') as directory:
        root = Path(directory)
        cert, key = root / 'cert.pem', root / 'key.pem'
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
            '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost',
            '-keyout', str(key), '-out', str(cert)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        server.socket = context.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        env = dict(os.environ)
        for name in ('CURL_CA_BUNDLE', 'SSL_CERT_FILE', 'SSL_CERT_DIR', 'OPENSSL_CONF'):
            env.pop(name, None)
        try:
            for probe in args.probe:
                probe = str(Path(probe).resolve(strict=True))
                origin = f'https://localhost:{server.server_port}'
                subprocess.run([probe, origin + '/stream', 'default', 'reject'], env=env, check=True)
                for path in ('/stream', '/redirect', '/gzip', '/auth'):
                    result = subprocess.run([probe, origin + path, str(cert), 'accept'],
                        env=env, check=True, stdout=subprocess.PIPE)
                    if result.stdout != BODY:
                        raise AssertionError(f'corrupted HTTPS payload: {probe} {path}')
                # A trusted certificate still must match the URL hostname.
                subprocess.run([probe, f'https://127.0.0.1:{server.server_port}/stream', str(cert), 'reject'],
                    env=env, check=True)
                print(f'PASS: {probe}: untrusted certificate/hostname rejected; trusted TLS SSE, redirect, gzip, Basic auth intact')
        finally:
            server.shutdown()
            server.server_close()


if __name__ == '__main__':
    main()
