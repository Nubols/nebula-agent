#!/usr/bin/env python3
"""Build once, then exercise the same artifact in minimal distro userlands."""
import argparse
import functools
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import threading
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE / 'fixtures'))
from provider import start as start_provider


def command(*args, **kwargs):
    kwargs.setdefault("timeout", 300)
    result = subprocess.run(args, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, **kwargs)
    if result.returncode:
        raise RuntimeError(f'{args}: exit {result.returncode}\n{result.stdout[-3000:]}\n{result.stderr[-3000:]}')
    return result.stdout


def wait_for(predicate, label, seconds=30):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            if predicate():
                return
        except (OSError, urllib.error.URLError):
            pass
        time.sleep(.05)
    raise AssertionError('Timed out: ' + label)


def request(port, path, body=None, token=None):
    headers = {'Content-Type': 'application/json'}
    if token:
        headers['Authorization'] = 'Bearer ' + token
    req = urllib.request.Request(f'http://127.0.0.1:{port}{path}',
                                 data=None if body is None else json.dumps(body).encode(), headers=headers)
    with urllib.request.urlopen(req, timeout=15) as response:
        return response.read().decode()


def test_target(name, target, artifact, output, release_dir=None, refresh=False):
    image = 'nebula-compat:' + hashlib.sha256(json.dumps([target, bool(release_dir)], sort_keys=True).encode()).hexdigest()[:12]
    packages = target['packages']
    if release_dir:
        manager = 'dnf' if name.startswith('fedora') else 'apt-get'
        packages += ' && ' + manager + ' install -y ' + ' '.join(target['installer_packages'])
    dockerfile = f"FROM {target['image']}\nRUN {packages}\n"

    print('Preparing', name, flush=True)
    log = command('docker', 'build', *(['--no-cache'] if refresh else []), '-t', image, '-', input=dockerfile)
    (output / f'{name}-image.log').write_text(log)
    with tempfile.TemporaryDirectory(prefix='nebula-compat-') as temporary:
        work = Path(temporary)
        work.chmod(0o755)  # The cap-dropped container root may read the public fixture CA.
        for directory in ('home', 'state', 'project'):
            (work / directory).mkdir()
        (work / 'project/task.txt').write_text('BEFORE')
        command('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                '-subj', '/CN=nebula-fixture', '-addext', 'subjectAltName=IP:127.0.0.1',
                '-keyout', str(work / 'key.pem'), '-out', str(work / 'ca.pem'))
        (work / 'key.pem').chmod(0o600)
        provider, requests = start_provider(str(work / 'ca.pem'), str(work / 'key.pem'))
        port_socket = socket.socket()
        port_socket.bind(('127.0.0.1', 0))
        port = port_socket.getsockname()[1]
        port_socket.close()
        config = {'provider': 'openai', 'protocol': 'chat_completions', 'model': 'fixture',
                  'api_key': 'fixture-only', 'url': f'https://127.0.0.1:{provider.server_port}/chat/completions',
                  'auto_summarize': False, 'port': port, 'http_token': 'compat-fixture-only'}
        (work / 'state/config.json').write_text(json.dumps(config))
        container = None
        installer = None
        try:
            container = command('docker', 'run', '-d', '--rm', '--network', 'host',
                                '--cap-drop', 'ALL', '--security-opt', 'no-new-privileges',
                                '--pids-limit', '128', '--memory', '512m',
                                '--user', f'{os.getuid()}:{os.getgid()}', '-e', 'HOME=/work/home',
                                '-v', f'{work}:/work', '-v', f'{artifact}:/artifact:ro',
                                '-v', f'{ROOT / "scripts/install.sh"}:/installer/install.sh:ro',
                                '-w', '/work/project', image, 'sleep', 'infinity').strip()

            def execute(*args, check=True, env=()):
                cmd = ['docker', 'exec', *env, container, *args]
                if check:
                    return command(*cmd)
                return subprocess.run(cmd, text=True, capture_output=True, timeout=40)

            common = ['/artifact/nebula', '--workspace', '/work/project', '--nebula-dir', '/work/state']
            started = execute('/artifact/nebula', '--version', check=False, env=('-e', 'PATH=/no-helper-programs'))
            assert started.returncode == 0, started.stderr
            version = json.loads(started.stdout)
            assert version['version'] == json.loads((artifact / 'manifest.json').read_text())['version']['version']
            execute('/artifact/nebula', '--help', env=('-e', 'PATH=/no-helper-programs'))
            # Unknown CA must fail, then adding the CA must make the same endpoint work.
            untrusted = execute(*common, '--batch', 'ANSWER', '--output', 'json', check=False)
            assert untrusted.returncode == 1 and 'COMPAT_OK' not in untrusted.stdout, untrusted
            bundle = '/etc/ssl/certs/ca-certificates.crt'
            execute('test', '-f', bundle)
            command('docker', 'exec', '--user', '0', container, 'bash', '-c', f'chmod u+w {bundle} && cat /work/ca.pem >> {bundle}')
            result = json.loads(execute(*common, '--batch', 'COMPAT', '--yes', '--output', 'json'))
            assert result['status'] == 'completed' and not result['tool_errors'], result
            assert (work / 'project/task.txt').read_text() == 'AFTER'
            assert (work / 'project/checked').read_text() == 'verified'
            history = json.loads((work / 'state/chats' / (result['session_id'] + '.json')).read_text())
            assert history, 'No durable history'
            settings = work / 'state/chats' / (result['session_id'] + '.session')
            (output / (name + '-recorded-state.json')).write_text(json.dumps({
                'origin': {'version': version, 'artifact_sha256': hashlib.sha256((artifact / 'nebula').read_bytes()).hexdigest()},
                'session_id': result['session_id'], 'history': history,
                'settings': json.loads(settings.read_text()) if settings.exists() else None,
            }, indent=2) + '\n')
            legacy = json.loads((HERE / 'fixtures/session-0.1.0.json').read_text())
            legacy_id = legacy['session_id']
            (work / 'state/chats' / (legacy_id + '.json')).write_text(json.dumps(legacy['history']))
            (work / 'state/chats' / (legacy_id + '.session')).write_text(json.dumps(legacy['settings']))
            snapshot = (work / 'state/config.json').read_bytes()
            # Reopen durable history through the HTTP adapter, then append another turn.
            command('docker', 'exec', '-d', container, 'bash', '-c',
                    'echo $$ > /work/http.pid; exec ' + ' '.join(common) + ' --serve >/work/http.log 2>&1')
            wait_for(lambda: json.loads(request(port, '/health/ready'))['ready'], 'HTTP readiness')
            try:
                request(port, '/chats')
                raise AssertionError('HTTP accepted missing bearer token')
            except urllib.error.HTTPError as error:
                assert error.code in (401, 403)
            chats = request(port, '/chats', token='compat-fixture-only')
            assert result['session_id'] in chats
            streamed = request(port, '/chat/' + result['session_id'], {'message': 'CONTINUE'}, 'compat-fixture-only')
            assert 'COMPAT_OK' in streamed, streamed[-2000:]
            assert any(any(m.get('content') == 'CONTINUE' for m in r['messages']) and
                       any(m['role'] == 'tool' for m in r['messages']) for r in requests), 'Lost prior tool history'
            legacy_stream = request(port, '/chat/' + legacy_id, {'message': 'LEGACY_REOPEN'}, 'compat-fixture-only')
            assert 'COMPAT_OK' in legacy_stream
            assert any(any(m.get('content') == 'LEGACY_REOPEN' for m in r['messages']) and
                       any(m['role'] == 'tool' for m in r['messages']) for r in requests), 'Lost v0.1.0 history'
            execute('bash', '-c', f"kill -TERM {int((work / 'http.pid').read_text())}")
            slow = subprocess.Popen(['docker', 'exec', container, 'bash', '-c',
                    'echo $$ > /work/job.pid; exec ' + ' '.join(common) + ' --batch SLOW --yes --output json'],
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                wait_for(lambda: (work / 'project/child.pid').exists(), 'Bash descendant started')
                execute('bash', '-c', f"kill -INT {int((work / 'job.pid').read_text())}")
                stdout, stderr = slow.communicate(timeout=10)
                assert slow.returncode == 130, (stdout, stderr)
                assert json.loads(stdout)['status'] == 'cancelled'
                assert not (work / 'project/survived').exists()
                for file in ('shell.pid', 'child.pid'):
                    pid = (work / 'project' / file).read_text().strip()
                    probe = execute('bash', '-c', f'test ! -e /proc/{pid}/stat || grep -q ") Z " /proc/{pid}/stat', check=False)
                    assert probe.returncode == 0, 'Owned subprocess survived: ' + pid
            finally:
                if slow.poll() is None:
                    slow.kill()
                    slow.wait()
            assert snapshot == (work / 'state/config.json').read_bytes(), 'Settings unexpectedly rewritten'
            installer_checks = []
            if release_dir:
                class Download(SimpleHTTPRequestHandler):
                    def log_message(self, *_): pass
                installer = ThreadingHTTPServer(('127.0.0.1', 0),
                    functools.partial(Download, directory=str(release_dir)))
                threading.Thread(target=installer.serve_forever, daemon=True).start()
                (work / 'home/.nebula').mkdir()
                (work / 'home/.nebula/keep').write_text('unchanged')
                install = ['sh', '/installer/install.sh', '--prefix', '/work/installed', '--base-url',
                           f'http://127.0.0.1:{installer.server_port}', '--non-interactive']
                execute(*install)
                assert hashlib.sha256((work / 'installed/bin/nebula').read_bytes()).hexdigest() == hashlib.sha256((artifact / 'nebula').read_bytes()).hexdigest()
                execute('/work/installed/bin/nebula', '--version')
                execute(*install, '--uninstall')
                assert (work / 'home/.nebula/keep').read_text() == 'unchanged'
                installer_checks.append('installer-install-run-uninstall')
            versions = execute('rpm', '-qa') if name.startswith('fedora') else execute('dpkg-query', '-W')
            (output / (name + '-packages.txt')).write_text(versions)
            return {'target': name, 'image': target['image'], 'status': 'passed',
                    'kernel': execute('uname', '-r').strip(), 'version': version,
                    'runtime_image': command('docker', 'image', 'inspect', image, '--format', '{{.Id}}').strip(),
                    'loader_diagnostics': started.stderr.strip(),
                    'artifact_sha256': hashlib.sha256((artifact / 'nebula').read_bytes()).hexdigest(),
                    'checks': ['no-helper-startup', 'tls-rejection-and-trust', 'streamed-file-and-bash-tools',
                               'http-auth', 'durable-resume', 'legacy-session-resume', 'cancellation-and-process-cleanup', 'settings-preserved'] + installer_checks}
        finally:
            if installer:
                installer.shutdown(); installer.server_close()
            provider.shutdown()
            provider.server_close()
            if container:
                command('docker', 'rm', '-f', container)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--artifact', type=Path, required=True, help='directory containing nebula and manifest.json')
    parser.add_argument('--output', type=Path, required=True, help='NEW results directory outside the repository')
    parser.add_argument('--targets', nargs='+')
    parser.add_argument('--refresh', action='store_true', help='Refresh patched target packages instead of using Docker build cache')
    parser.add_argument('--release', type=Path, help='Also install/run/uninstall this packaged release in every target')
    args = parser.parse_args()
    artifact, output = args.artifact.resolve(), args.output.resolve()
    if ROOT == output or ROOT in output.parents:
        parser.error('Generated reports must be outside the source repository')
    output.mkdir(parents=True, exist_ok=False)
    matrix = json.loads((HERE / 'matrix.json').read_text())
    expected = json.loads((artifact / 'manifest.json').read_text())['sha256']
    assert hashlib.sha256((artifact / 'nebula').read_bytes()).hexdigest() == expected, 'Artifact checksum mismatch'
    results = []
    for name in args.targets or matrix['targets']:
        try:
            result = test_target(name, matrix['targets'][name], artifact, output, args.release.resolve() if args.release else None, args.refresh)
        except Exception as error:
            result = {'target': name, 'status': 'failed', 'error': str(error)}
        results.append(result)
        print(json.dumps(result), flush=True)
        (output / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    return int(any(result['status'] != 'passed' for result in results))


if __name__ == '__main__':
    sys.exit(main())
