#!/usr/bin/env python3
"""Compare isolated single-agent TUI memory across optional native builds."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import pty
import select
import statistics
import struct
import subprocess
import tempfile
import termios
import threading
import time

from metrics import Sampler
from metadata import git_metadata
from mock_provider import Server


def measure(binary, output, settle):
    output.mkdir()
    provider = Server(('127.0.0.1', 0))
    provider.config = dict(hold_seconds=.3, reply_bytes=4096, chunk_bytes=1024)
    threading.Thread(target=provider.serve_forever, daemon=True).start()
    process = sampler = None
    master = slave = None
    transcript = bytearray()
    try:
        with tempfile.TemporaryDirectory(prefix='nubols-size-') as directory:
            root = Path(directory)
            state = root / 'state'
            (state / 'chats').mkdir(parents=True)
            (state / 'config.json').write_text(json.dumps(dict(provider='mock', model='mock-model',
                url=f'http://127.0.0.1:{provider.server_port}/agent')))
            history = state / 'chats/profile.json'
            history.write_text(json.dumps([dict(role='user', content='seed'), dict(role='assistant', content='ack')]))
            (state / 'chats/profile.session').write_text(json.dumps(dict(cwd=directory, project_root=directory)))
            env = {k: v for k, v in os.environ.items() if not k.startswith('NUBOLS_')}
            env.update(HOME=directory, TERM='xterm-256color')
            master, slave = pty.openpty()
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 100, 0, 0))
            process = subprocess.Popen([str(binary), '--continue', '--workspace', directory,
                '--nubols-dir', str(state)], stdin=slave, stdout=slave, stderr=slave, env=env, start_new_session=True)
            os.close(slave)
            slave = None
            sampler = Sampler(process.pid, output)

            def drain():
                while select.select([master], [], [], 0)[0]:
                    try:
                        transcript.extend(os.read(master, 65536))
                    except OSError:
                        break

            def wait_for(condition, timeout=45):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    drain()
                    if condition():
                        return
                    if process.poll() is not None:
                        raise RuntimeError(transcript.decode(errors='replace'))
                    time.sleep(.02)
                raise TimeoutError(transcript.decode(errors='replace'))

            def settle_for():
                deadline = time.monotonic() + settle
                while time.monotonic() < deadline:
                    drain()
                    time.sleep(.02)

            wait_for(lambda: b'Q: All chats' in transcript)
            os.write(master, b'\r')
            wait_for(lambda: b'>' in transcript)
            settle_for()
            startup = sampler.snapshot('startup')
            sampler.phase = 'active'
            start = time.monotonic()
            os.write(master, b'Measure one response\r')

            def saved():
                try:
                    messages = json.loads(history.read_text())
                    return any(m.get('role') == 'assistant' and m.get('content') == 'x' * 4096 for m in messages)
                except (OSError, json.JSONDecodeError):
                    return False

            wait_for(saved)
            completion_seconds = time.monotonic() - start
            sampler.phase = 'idle'
            settle_for()
            idle = sampler.snapshot('idle')
            sampler.finish()
            if sampler.errors:
                raise RuntimeError(f'incomplete memory sampling: {sampler.errors}')
            os.write(master, b'/exit\r')
            wait_for(lambda: process.poll() is not None)
            if process.returncode != 0:
                raise RuntimeError(f'runtime exit status {process.returncode}')
            if provider.stats['requests'] != 1 or provider.stats['disconnected']:
                raise RuntimeError(f'unexpected provider workload: {provider.stats}')
            result = dict(binary=str(binary), sha256=hashlib.sha256(binary.read_bytes()).hexdigest(),
                binary_bytes=binary.stat().st_size, startup=startup, idle=idle,
                cpu_seconds=idle['status']['cpu_seconds'] - startup['status']['cpu_seconds'],
                completion_seconds=completion_seconds, provider=dict(provider.stats), exit_status=process.returncode,
                sample_errors=sampler.errors, dependencies=subprocess.check_output(['ldd', str(binary)], text=True))
            manifest = binary.parent / 'curl/manifest.json'
            if manifest.exists():
                result['private_curl'] = json.loads(manifest.read_text())
                result['private_curl']['library_sha256'] = hashlib.sha256(
                    (binary.parent / 'curl/lib/libcurl.so.4').read_bytes()).hexdigest()
            (output / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
            return result
    finally:
        if sampler is not None:
            sampler.finish()
        if process is not None and process.poll() is None:
            process.kill()
            process.wait(timeout=5)
        for fd in (master, slave):
            if fd is not None:
                os.close(fd)
        (output / 'transcript.txt').write_bytes(transcript)
        provider.shutdown()
        provider.server_close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', action='append', required=True, help='NAME=/path/to/nubols')
    parser.add_argument('--repeats', type=int, default=3)
    parser.add_argument('--settle-seconds', type=float, default=5)
    parser.add_argument('--output', type=Path, default=Path('profiling/results') / ('size-' + time.strftime('%Y%m%d-%H%M%S')))
    args = parser.parse_args()
    if args.repeats < 1 or args.settle_seconds < 0:
        parser.error('repeats must be positive and settle-seconds nonnegative')
    binaries = {}
    for item in args.binary:
        name, separator, path = item.partition('=')
        if not separator or not name or not all(c.isalnum() or c in '-_' for c in name) or name in binaries:
            parser.error('each binary needs a unique simple NAME=path')
        binaries[name] = Path(path).resolve(strict=True)
    args.output.mkdir(parents=True, exist_ok=False)
    metadata = dict(workload='real PTY, HTTP localhost mock, one 4096-byte reply, 1024-byte chunks, .3s hold',
        repeats=args.repeats, settle_seconds=args.settle_seconds, uname=list(os.uname()),
        affinity=sorted(os.sched_getaffinity(0)), allocator_environment={k: os.environ.get(k) for k in
            ('MALLOC_ARENA_MAX', 'GLIBC_TUNABLES', 'LD_PRELOAD', 'LD_LIBRARY_PATH')})
    identity = git_metadata(Path(__file__).resolve().parent.parent)
    metadata['git_revision'] = identity['revision']
    metadata['git_status'] = identity['status']
    (args.output / 'metadata.json').write_text(json.dumps(metadata, indent=2) + '\n')
    results = {name: [] for name in binaries}
    # Interleave builds so warm caches/host drift do not favor one whole batch.
    for repeat in range(args.repeats):
        for name, binary in binaries.items():
            print(f'{name}: repetition {repeat + 1}/{args.repeats}', flush=True)
            results[name].append(measure(binary, args.output / f'{name}-{repeat + 1}', args.settle_seconds))
    rows = ['# Optional build measurements', '', metadata['workload'] + '.', '',
        'Medians; RAM uses precise summed smaps RSS. PSS depends on host sharing.', '',
        '| Build | Binary MiB | Idle RSS MiB | Libraries MiB | Executable MiB | CPU seconds | Completion seconds |',
        '| --- | ---: | ---: | ---: | ---: | ---: | ---: |']
    summary = {}
    for name, runs in results.items():
        median = lambda f: statistics.median(f(run) for run in runs)
        categories = lambda run: run['idle']['maps']['categories_kib']
        values = dict(binary_mib=median(lambda r: r['binary_bytes']) / 1048576,
            idle_rss_mib=median(lambda r: sum(c['Rss'] for c in categories(r).values())) / 1024,
            libraries_mib=median(lambda r: categories(r)['libraries']['Rss']) / 1024,
            executable_mib=median(lambda r: categories(r)['file']['Rss']) / 1024,
            cpu_seconds=median(lambda r: r['cpu_seconds']), completion_seconds=median(lambda r: r['completion_seconds']))
        summary[name] = values
        rows.append('| ' + name + ' | ' + ' | '.join(f'{v:.3f}' for v in values.values()) + ' |')
    rows.extend(['', 'This fixture uses plaintext loopback HTTP. TLS transport checks are separate;',
        'these RAM figures do not measure HTTPS certificate parsing or handshakes.',
        'The slim comparison also changes curl version, so it does not isolate protocol removal alone.'])
    (args.output / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
    (args.output / 'report.md').write_text('\n'.join(rows) + '\n')
    print('\n'.join(rows))


if __name__ == '__main__':
    main()
