#!/usr/bin/env python3
"""Exercise real archives through HTTP and interruption; never touch the real HOME."""
import argparse
import functools
import hashlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import socket
import signal
import subprocess
import tempfile
import threading
import time

from run import ROOT, HERE, request, wait_for, start_provider


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', type=Path, required=True, help='directory with latest.txt and vVERSION/')
    parser.add_argument('--previous', type=Path, help='Optional older real release for upgrade/rollback')
    parser.add_argument('--output', type=Path, help='Save evidence JSON outside the repository')
    args = parser.parse_args()
    if args.output and (args.output.resolve() == ROOT or ROOT in args.output.resolve().parents):
        parser.error('Evidence must be outside the repository')
    assert os.getuid() != 0, 'Run installer checks as a non-root user'
    script = ROOT / 'scripts/install.sh'
    mode, started, release = ['normal'], threading.Event(), threading.Event()
    with tempfile.TemporaryDirectory(prefix='nubols-install-') as directory:
        root = Path(directory)
        web, home, prefix = root / 'web', root / 'home', root / 'prefix with spaces'
        web.mkdir(); home.mkdir()
        (home / '.nubols').mkdir()
        sentinel = home / '.nubols/config.json'
        provider, requests = start_provider()
        with socket.socket() as port_socket:
            port_socket.bind(('127.0.0.1', 0))
            port = port_socket.getsockname()[1]
        project = root / 'project'
        project.mkdir()
        config = json.dumps({'provider': 'openai', 'protocol': 'chat_completions', 'model': 'fixture',
            'api_key': 'fixture-only', 'url': f'http://127.0.0.1:{provider.server_port}/chat/completions',
            'auto_summarize': False, 'port': port, 'http_token': 'install-fixture'})
        sentinel.write_text(config)
        legacy = json.loads((HERE / 'fixtures/session-0.1.0.json').read_text())
        chats = home / '.nubols/chats'
        chats.mkdir()
        (chats / (legacy['session_id'] + '.json')).write_text(json.dumps(legacy['history']))
        (chats / (legacy['session_id'] + '.session')).write_text(json.dumps(legacy['settings']))
        for source in [args.previous, args.release]:
            if source:
                for path in source.resolve().glob('v*'):
                    if path.is_dir(): shutil.copytree(path, web / path.name)
        version = (args.release / 'latest.txt').read_text().strip()
        old = (args.previous / 'latest.txt').read_text().strip() if args.previous else version
        (web / 'latest.txt').write_text(old)

        class Handler(SimpleHTTPRequestHandler):
            def log_message(self, *_): pass
            def do_GET(self):
                if self.path.endswith('/SHA256SUMS') and mode[0] in ('corrupt', 'slow'):
                    # A changed checksum, so the installer does not treat the
                    # installed version as current and downloads the archive.
                    body = ('0' * 64 + '  nubols-linux-x86_64.tar.gz\n').encode()
                    self.send_response(200); self.send_header('Content-Length', str(len(body))); self.end_headers()
                    self.wfile.write(body)
                    return
                if self.path.endswith('.tar.gz') and mode[0] in ('corrupt', 'slow'):
                    self.send_response(200); self.end_headers()
                    self.wfile.write(b'not-the-archive'); self.wfile.flush()
                    if mode[0] == 'slow':
                        started.set(); release.wait(20)
                    return
                super().do_GET()

        server = ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Handler, directory=str(web)))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        env = {k: v for k, v in os.environ.items() if not k.startswith('NUBOLS_')}
        env['HOME'] = str(home)
        base = f'http://127.0.0.1:{server.server_port}'
        common = ['/bin/sh', str(script), '--prefix', str(prefix), '--base-url', base, '--non-interactive']

        def invoke(*flags, success=True, extra_env=None):
            retained = {p.name: p.read_bytes() for p in chats.iterdir() if p.is_file()}
            result = subprocess.run(common + list(flags), env=extra_env or env, text=True, capture_output=True, timeout=15)
            assert (result.returncode == 0) == success, (flags, result.stdout, result.stderr)
            assert sentinel.read_text() == config
            assert retained == {p.name: p.read_bytes() for p in chats.iterdir() if p.is_file()}, 'Installer changed conversations'
            return result

        def resume(marker):
            process = subprocess.Popen([str(prefix / 'bin/nubols'), '--nubols-dir', str(home / '.nubols'),
                '--workspace', str(project), '--serve'], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            try:
                wait_for(lambda: json.loads(request(port, '/health/ready'))['ready'], 'installed HTTP readiness')
                stream = request(port, '/chat/' + legacy['session_id'], {'message': marker}, 'install-fixture')
                assert 'COMPAT_OK' in stream
                assert any(any(m.get('content') == marker for m in r['messages']) and
                           any(m['role'] == 'tool' for m in r['messages']) for r in requests), 'Installed binary lost history'
            finally:
                process.terminate()
                process.communicate(timeout=10)

        def binary_hash(): return hashlib.sha256((prefix / 'bin/nubols').read_bytes()).hexdigest()

        def updates_itself():
            # Releases before 0.2.0 have no `nubols update`.
            return subprocess.run([str(prefix / 'bin/nubols'), 'update', '--help'], env=env,
                                  capture_output=True, timeout=15).returncode == 0

        def update(*flags):
            result = subprocess.run([str(prefix / 'bin/nubols'), 'update', *flags], env=env, text=True,
                                    capture_output=True, timeout=60)
            assert result.returncode == 0, (flags, result.stdout, result.stderr)
            assert sentinel.read_text() == config
            return result
        checks = []
        try:
            invoke()
            initial = binary_hash()
            assert json.loads(subprocess.check_output([str(prefix / 'bin/nubols'), '--version']))['version'] == old
            assert 'already up to date' in invoke().stdout; assert binary_hash() == initial
            resume('INSTALL_OLD')
            checks += ['clean-install', 'reinstall', 'user-data-preserved']
            mode[0] = 'corrupt'
            assert 'checksum mismatch' in invoke(success=False).stderr
            assert binary_hash() == initial
            mode[0] = 'normal'
            invoke('--version', '999.0.0', success=False)
            assert binary_hash() == initial
            checks += ['corrupt-download', 'missing-release']
            mode[0] = 'slow'
            process = subprocess.Popen(common, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                assert started.wait(10), 'Download did not start'
                descendants = Path(f'/proc/{process.pid}/task/{process.pid}/children').read_text().split()
                process.terminate()
                stdout, stderr = process.communicate(timeout=5)
                assert process.returncode == 130, (stdout, stderr)
                assert all(not Path('/proc/' + pid).exists() for pid in descendants), 'Download survived termination'
            finally:
                release.set()
                if process.poll() is None: process.kill(); process.wait()
            mode[0] = 'normal'
            assert binary_hash() == initial
            invoke()  # Interrupted installation must not leave a stuck lock.
            assert not list((prefix / 'lib/nubols').glob('.stage.*'))
            checks.append('interrupted-install-and-recovery')
            unsafe = root / 'symlink-prefix'
            unsafe.symlink_to(prefix, target_is_directory=True)
            invoke('--prefix', str(unsafe), success=False)
            assert binary_hash() == initial
            checks.append('unsafe-prefix-refused')
            if args.previous:
                assert old != version, 'Upgrade fixture must have a distinct actual version'
                (web / 'latest.txt').write_text(version)
                if updates_itself():
                    # The installed binary updates itself with its embedded
                    # installer, reusing the recorded release hosting.
                    assert f'{old} -> {version}' in update('--check').stdout
                    assert binary_hash() == initial
                    assert f'Updated Nubols {old} -> {version}' in update().stdout
                    assert 'already up to date' in update().stdout
                    assert 'is up to date' in update('--check').stdout
                    checks += ['update-check', 'self-update', 'update-when-current']
                else:
                    invoke()
                assert json.loads(subprocess.check_output([str(prefix / 'bin/nubols'), '--version']))['version'] == version
                upgraded = binary_hash()
                resume('INSTALL_NEW')
                if updates_itself():
                    update('--rollback')
                    checks.append('update-rollback')
                else:
                    invoke('--rollback')
                assert binary_hash() == initial
                resume('INSTALL_ROLLBACK')
                checks += ['upgrade', 'rollback', 'retained-session-after-upgrade-and-rollback']
            invoke('--uninstall')
            assert not (prefix / 'bin/nubols').exists()
            assert not (prefix / 'lib/nubols').exists()
            checks.append('uninstall-preserves-state')
            evidence = {'status': 'passed', 'checks': checks, 'version': version, 'previous': old,
                        'artifact_sha256': upgraded if args.previous else initial,
                        'previous_sha256': initial}
            if args.output:
                args.output.parent.mkdir(parents=True, exist_ok=True)
                args.output.write_text(json.dumps(evidence, indent=2) + '\n')
            print(json.dumps(evidence))
        finally:
            release.set(); server.shutdown(); server.server_close()
            provider.shutdown(); provider.server_close()


if __name__ == '__main__':
    main()
