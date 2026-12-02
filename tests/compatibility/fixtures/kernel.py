#!/usr/bin/env python3
"""Booted-guest checks; Python is test tooling, never an Agent runtime dependency."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request

binary, provider_url, require_unavailable = sys.argv[1:]
root = Path(tempfile.mkdtemp(prefix='nubols-kernel-', dir=Path.home()))
state, workspace = root / 'state', root / 'workspace'
state.mkdir(); workspace.mkdir()
(root / 'readable').write_text('OUTSIDE_READ_OK')
(state / 'config.json').write_text(json.dumps({'provider': 'openai', 'protocol': 'chat_completions',
    'model': 'fixture', 'api_key': 'fixture-only', 'url': provider_url, 'auto_summarize': False,
    'port': 18777, 'http_token': 'kernel-fixture'}))
env = {k: v for k, v in os.environ.items() if not k.startswith('NUBOLS_')}
env.update(HOME=str(root), TERM='xterm-256color')
common = [binary, '--workspace', str(workspace), '--nubols-dir', str(state)]
abi = ctypes.CDLL(None, use_errno=True).syscall(444, None, 0, 1)
if require_unavailable == 'yes':
    assert abi < 1, 'Guest did not actually boot without Landlock'


def batch(prompt, mode):
    process = subprocess.run(common + ['--batch', prompt, '--security', mode, '--yes', '--output', 'json'],
        env=env, cwd=workspace, text=True, capture_output=True, timeout=20)
    assert process.returncode == 0, (process.stdout, process.stderr)
    return json.loads(process.stdout)


try:
    checks = []
    result = batch('SANDBOX_OUTSIDE', 'default')
    assert not result['tool_errors'] and (root / 'escape').read_text() == 'escaped'
    (root / 'escape').unlink()
    result = batch('SANDBOX_INSIDE', 'sandbox')
    if abi >= 1:
        assert not result['tool_errors'] and (workspace / 'inside').read_text() == 'inside'
        result = batch('SANDBOX_OUTSIDE', 'sandbox')
        assert result['tool_errors'] and not (root / 'escape').exists()
        result = batch('READ_OUTSIDE', 'sandbox')
        assert not result['tool_errors']
        assert 'OUTSIDE_READ_OK' in Path(result['session_path']).read_text()
        checks.append('landlock-write-confinement-and-outside-reads')
    else:
        assert result['tool_errors'] and 'Landlock is unavailable' in json.dumps(result)
        assert not (workspace / 'inside').exists(), 'Sandbox silently weakened'
        checks.append('landlock-unavailable-fails-closed')
    for stop in (signal.SIGINT, signal.SIGTERM):
        for name in ('shell.pid', 'child.pid', 'survived'):
            (workspace / name).unlink(missing_ok=True)
        process = subprocess.Popen(common + ['--batch', 'SLOW', '--yes', '--output', 'json'],
            env=env, cwd=workspace, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 10
            while not (workspace / 'child.pid').exists() and time.monotonic() < deadline: time.sleep(.05)
            assert (workspace / 'child.pid').exists(), 'No owned Bash child'
            child = int((workspace / 'child.pid').read_text())
            process.send_signal(stop)
            stdout, stderr = process.communicate(timeout=10)
            assert process.returncode == 130 and json.loads(stdout)['status'] == 'cancelled', (stdout, stderr)
            status = Path(f'/proc/{child}/stat')
            assert not status.exists() or ') Z ' in status.read_text(), 'Bash child survived cancellation'
            assert not (workspace / 'survived').exists()
        finally:
            if process.poll() is None: process.kill(); process.wait()
    checks.append('signal-cancellation-and-owned-process-cleanup')
    watched = workspace / 'watched'
    watched.mkdir()
    (state / 'hooks.json').write_text(json.dumps({'hooks': [{'name': 'kernel-watch', 'event': 'file',
        'path': str(watched), 'default': True, 'prompt': 'INOTIFY_EVENT'}]}))
    with (root / 'http.log').open('w') as log:
        server = subprocess.Popen(common + ['--serve'], env=env, cwd=workspace, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                try:
                    if urllib.request.urlopen('http://127.0.0.1:18777/health/ready', timeout=1).status == 200:
                        break
                except OSError: time.sleep(.1)
            else: raise AssertionError('HTTP did not become ready: ' + (root / 'http.log').read_text())
            history = state / 'chats/default.json'
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                (watched / 'event').write_text(str(time.time()))
                if history.exists() and 'INOTIFY_EVENT' in history.read_text(): break
                time.sleep(.2)
            else: raise AssertionError('No inotify-triggered conversation')
            checks.append('inotify-hook')
        finally:
            server.terminate(); server.wait(timeout=10)
    master, slave = pty.openpty()
    process = subprocess.Popen(common, env=env, cwd=workspace, stdin=slave, stdout=slave, stderr=slave)
    os.close(slave)
    try:
        transcript = b''
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]: transcript += os.read(master, 65536)
            if b'> ' in transcript:
                os.write(master, b'/exit\n')
                break
        else: raise AssertionError('No interactive TUI prompt: ' + repr(transcript[-2000:]))
        assert process.wait(timeout=10) == 0
        checks.append('real-pty-startup-and-exit')
    finally:
        if process.poll() is None: process.kill(); process.wait()
        os.close(master)
    print(json.dumps({'kernel': os.uname().release, 'landlock_abi': abi, 'checks': checks,
        'cmdline': Path('/proc/cmdline').read_text().strip(),
        'artifact_sha256': hashlib.sha256(Path(binary).read_bytes()).hexdigest()}))
finally:
    import shutil
    shutil.rmtree(root)
