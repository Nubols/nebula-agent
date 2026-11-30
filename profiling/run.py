#!/usr/bin/env python3
"""Exercise the real runtime with an isolated offline provider; Linux/WSL only."""
import argparse
import concurrent.futures
import csv
import dataclasses
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import traceback
import urllib.request
import urllib.error

from metrics import Sampler, descendants, slope, status
from metadata import git_metadata

HERE = Path(__file__).resolve().parent


@dataclasses.dataclass
class Workload:
    name: str
    concurrency: int = 1
    rounds: int = 1
    mode: str = 'chat'
    hooks: bool = False
    tools: bool = False
    context_bytes: int = 0
    reply_bytes: int = 4096
    chunk_bytes: int = 1024
    hold_seconds: float = .5
    chunk_delay: float = 0
    reader_delay: float = 0
    churn: bool = False


def plan(suite, concurrency):
    if suite == 'smoke':
        return [Workload('sequential', rounds=3, hold_seconds=.1),
                Workload('parallel', concurrency=4, hold_seconds=.2),
                Workload('configured-hooks', concurrency=4, hooks=True, hold_seconds=.2),
                Workload('hook-fanout', concurrency=4, hooks=True, mode='hook', hold_seconds=.2),
                Workload('mixed', concurrency=4, hooks=True, mode='mixed', hold_seconds=.2),
                Workload('tools', concurrency=4, tools=True, hold_seconds=.05),
                Workload('context-and-stream', concurrency=4, context_bytes=65536,
                         reply_bytes=65536, chunk_bytes=256, chunk_delay=.001, hold_seconds=.1),
                Workload('reuse-soak', concurrency=4, rounds=5, hold_seconds=.05),
                Workload('session-churn', concurrency=4, rounds=5, churn=True, hold_seconds=.05),
                Workload('hook-reuse-soak', concurrency=4, rounds=5, mode='hook', hooks=True, hold_seconds=.05)]
    if suite == 'leak':
        return [Workload('reuse-soak', concurrency=4, rounds=8, tools=True, hold_seconds=.01),
                Workload('session-churn', concurrency=4, rounds=8, churn=True, hold_seconds=.01),
                Workload('hook-reuse-soak', concurrency=4, rounds=8, mode='hook', hooks=True, hold_seconds=.05),
                Workload('hook-session-churn', concurrency=4, rounds=8, mode='hook', hooks=True,
                         churn=True, hold_seconds=.05)]
    if suite == 'alloc':
        return [Workload('allocation-hotspots', concurrency=10, rounds=3, tools=True,
                         context_bytes=65536, reply_bytes=65536, hold_seconds=.05)]
    if suite == 'custom':
        return [Workload('custom', concurrency=concurrency)]
    workloads = [Workload('sequential', rounds=30, hold_seconds=.05)]
    for count in (1, 10, 25, 50, 100):
        workloads += [Workload(f'chat-{count}', concurrency=count, hold_seconds=1.5),
                      Workload(f'configured-hooks-{count}', concurrency=count, hooks=True, hold_seconds=1.5),
                      Workload(f'hook-fanout-{count}', concurrency=count, hooks=True,
                               mode='hook', hold_seconds=1.5)]
    workloads += [Workload('tools-100', concurrency=100, tools=True, hold_seconds=.2),
                  Workload('long-context-100', concurrency=100, context_bytes=262144, hold_seconds=1.5),
                  Workload('large-replies-100', concurrency=100, reply_bytes=1048576,
                           chunk_bytes=4096, hold_seconds=1.5),
                  Workload('slow-readers-25', concurrency=25, reply_bytes=524288,
                           reader_delay=.003),
                  Workload('mixed-100', concurrency=100, mode='mixed', hooks=True, hold_seconds=1.5),
                  Workload('reuse-soak', concurrency=10, rounds=12, hold_seconds=.1),
                  Workload('session-churn', concurrency=100, rounds=8, churn=True, hold_seconds=.2),
                  Workload('hook-reuse-soak', concurrency=10, rounds=12, mode='hook', hooks=True, hold_seconds=.2),
                  Workload('hook-session-churn', concurrency=100, rounds=8, mode='hook', hooks=True,
                           churn=True, hold_seconds=.2)]
    return workloads


def request(base, path, body=None, method=None, timeout=120):
    req = urllib.request.Request(base + path,
        data=json.dumps(body).encode() if body is not None else None, method=method,
        headers={'Authorization': 'Bearer profiling-only', 'Content-Type': 'application/json'})
    with urllib.request.urlopen(req, timeout=timeout) as response:
        raw = response.read()
        if not raw:
            return None
        return json.loads(raw) if 'application/json' in response.headers.get('Content-Type', '') else raw.decode()


def wait_for(predicate, timeout, description):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if predicate():
            return
        time.sleep(.05)
    raise RuntimeError('Timed out: ' + description)


def reserve_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def terminate(process, timeout=30, target=None):
    if process.poll() is not None:
        return process.returncode
    # Let instrumentation wrappers flush their output after the agent exits.
    # The entire owned process group is killed only on a failed shutdown.
    if target is not None:
        os.kill(target, signal.SIGTERM)
    else:
        os.killpg(process.pid, signal.SIGTERM)
    try:
        return process.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.wait()
        raise RuntimeError('Forced shutdown invalidates leak results')


def stream(base, chat, workload, timeout):
    start = time.monotonic()
    req = urllib.request.Request(base + '/chat/' + chat,
        data=json.dumps({'message': 'PROFILE WORK'}).encode(),
        headers={'Authorization': 'Bearer profiling-only', 'Content-Type': 'application/json'})
    received, first, done = 0, None, False
    admission_retries = 0
    while True:
        try:
            response = urllib.request.urlopen(req, timeout=max(.1, timeout - (time.monotonic() - start)))
            break
        except urllib.error.HTTPError as error:
            remaining = timeout - (time.monotonic() - start)
            raw = error.read()
            retry = error.headers.get('Retry-After')
            error.close()
            try:
                rejected = json.loads(raw).get('error') == 'runtime_overloaded'
                delay = float(retry)
            except (ValueError, TypeError):
                rejected, delay = False, 0
            # Only explicit pre-turn rejection is safe to retry. Resets,
            # partial streams and arbitrary 503s remain failures.
            if error.code != 503 or not rejected or not math.isfinite(delay) or delay < 0 or remaining <= delay:
                raise
            admission_retries += 1
            time.sleep(max(.01, delay))
    with response:
        for line in response:
            if not line.startswith(b'data: '):
                continue
            data = line[6:].strip()
            if data == b'[DONE]':
                done = True
                # Drain the HTTP chunk terminator rather than aborting the
                # socket while the server is finishing its response.
                continue
            event = json.loads(data)
            if event.get('type') == 'text':
                if first is None:
                    first = time.monotonic() - start
                received += len(event.get('content', '').encode())
                if workload.reader_delay:
                    time.sleep(workload.reader_delay)
            if event.get('type') in ('error', 'input_request') or event.get('status') in ('failed', 'stopped'):
                raise RuntimeError(f'{chat}: unexpected event {event}')
            if event.get('type') == 'tool_result' and 'error' in event.get('result', {}):
                raise RuntimeError(f'{chat}: failed tool {event}')
    if not done or received != workload.reply_bytes:
        raise RuntimeError(f'{chat}: incomplete SSE: done={done}, bytes={received}/{workload.reply_bytes}')
    return dict(chat=chat, seconds=time.monotonic() - start, first_text_seconds=first,
                bytes=received, admission_retries=admission_retries)


def percentile(values, fraction):
    values = sorted(value for value in values if value is not None)
    return values[min(len(values) - 1, max(0, math.ceil(len(values) * fraction) - 1))] if values else None


def wrapper(tool, output, binary):
    if tool == 'heaptrack':
        return ['heaptrack', '-o', str(output / 'heaptrack'), str(binary)]
    if tool == 'memcheck':
        return ['valgrind', '--tool=memcheck', '--leak-check=full', '--show-leak-kinds=all',
                '--errors-for-leak-kinds=definite,indirect', '--error-exitcode=97',
                '--log-file=' + str(output / 'memcheck.log'), str(binary)]
    if tool == 'callgrind':
        return ['valgrind', '--tool=callgrind', '--callgrind-out-file=' + str(output / 'callgrind.out'), str(binary)]
    if tool == 'perf':
        return ['perf', 'record', '-g', '--call-graph', 'dwarf', '-o', str(output / 'perf.data'), '--', str(binary)]
    return [str(binary)]


def execute(workload, args, output):
    output.mkdir(parents=True)
    provider = runtime = sampler = None
    runtime_pid = None
    result = dict(workload=dataclasses.asdict(workload), errors=[])
    latencies, waves, client_errors = [], [], []
    with tempfile.TemporaryDirectory(prefix='nebula-profile-') as directory:
        root = Path(directory)
        state, home = root / 'state', root / 'home'
        (state / 'chats').mkdir(parents=True)
        home.mkdir()
        workspace = home / 'workspace'
        workspace.mkdir()
        (workspace / 'fixture.txt').write_text(('profile fixture ' + 'a' * 80 + '\n') * 2000)
        ready = root / 'provider-ready.json'
        env = {key: value for key, value in os.environ.items() if not key.startswith('NEBULA_')}
        env.update(HOME=str(home), TERM='dumb')
        if args.sanitized:
            env['ASAN_OPTIONS'] = 'detect_leaks=1:halt_on_error=1:log_path=' + str(output / 'asan')
            env['LSAN_OPTIONS'] = 'exitcode=97:log_threads=1'
            env['UBSAN_OPTIONS'] = 'halt_on_error=1:print_stacktrace=1:log_path=' + str(output / 'ubsan')
        with (output / 'provider.log').open('w') as provider_log, (output / 'runtime.log').open('w') as runtime_log:
            try:
                provider = subprocess.Popen([sys.executable, str(HERE / 'mock_provider.py'), '--ready-file', str(ready)],
                    cwd=workspace, env=env, stdout=provider_log, stderr=provider_log, start_new_session=True)
                wait_for(lambda: ready.exists() or provider.poll() is not None, 10, 'mock provider startup')
                if provider.poll() is not None:
                    raise RuntimeError('Mock provider exited: see provider.log')
                mock = 'http://127.0.0.1:' + str(json.loads(ready.read_text())['port'])
                request(mock, '/configure', dataclasses.asdict(workload), timeout=args.timeout)
                base = f'http://127.0.0.1:{reserve_port()}'
                config = dict(port=int(base.rsplit(':', 1)[1]), http_bind='127.0.0.1', http_token='profiling-only',
                              provider='mock', model='profile-mock', url=mock + '/agent',
                              auto_summarize=False, context_limit=272000, safe_commands=['printf *'],
                              run_max_requests=8, run_max_seconds=int(args.timeout), run_max_total_tokens=1000000)
                (state / 'config.json').write_text(json.dumps(config))
                if workload.hooks:
                    (state / 'hooks.json').write_text(json.dumps({'hooks': [dict(name='profile-hook',
                        event='webhook', path='/profile-hook', default=False, prompt='PROFILE HOOK {{wave}}')]}))
                runtime_env = env.copy()
                if args.malloc_arenas is not None:
                    runtime_env['MALLOC_ARENA_MAX'] = str(args.malloc_arenas)
                runtime = subprocess.Popen(wrapper(args.tool, output, args.binary) +
                    ['--serve', '--workspace', str(workspace), '--nebula-dir', str(state)],
                    cwd=workspace, env=runtime_env, stdout=runtime_log, stderr=runtime_log, start_new_session=True)

                def ready_runtime():
                    if runtime.poll() is not None:
                        raise RuntimeError('Runtime exited before readiness; see runtime.log / profiler logs')
                    try:
                        return bool(request(base, '/health/ready', timeout=1).get('ready'))
                    except OSError:
                        return False
                wait_for(ready_runtime, args.timeout, 'runtime readiness')
                pid = runtime.pid
                # Valgrind executes the runtime in the wrapper PID; its /proc/exe
                # points to the instrumentation engine rather than our binary.
                if args.tool in ('heaptrack', 'perf'):
                    def find_runtime():
                        nonlocal pid
                        for candidate in descendants(runtime.pid):
                            try:
                                if Path(f'/proc/{candidate}/exe').resolve() == args.binary:
                                    pid = candidate
                                    return True
                            except OSError:
                                pass
                        return False
                    wait_for(find_runtime, 10, 'profiled child PID')
                runtime_pid = pid
                sampler = Sampler(pid, output, args.sample_seconds)
                startup = sampler.snapshot('startup')
                result['startup'] = startup
                http_count = (workload.concurrency if workload.mode == 'chat' else
                              0 if workload.mode == 'hook' else workload.concurrency // 2)
                hook_count = workload.concurrency - http_count
                seed = [{'role': 'user', 'content': 'seed ' + 'c' * workload.context_bytes},
                        {'role': 'assistant', 'content': 'seed acknowledgement'}]

                def prepare(wave):
                    names = ['profile-' + str(i) + (f'-wave-{wave}' if workload.churn else '')
                             for i in range(workload.concurrency)]
                    for i, name in enumerate(names):
                        (state / 'chats' / (name + '.json')).write_text(json.dumps(seed))
                        if wave == 0 or workload.churn:
                            claims = workload.hooks and (workload.mode == 'chat' or i >= http_count)
                            md = ('---\npermission:\n  list_files: allow\n  read_file: allow\n  bash: allow\n' +
                                  ('hooks:\n  - profile-hook\n' if claims else 'hooks: []\n') +
                                  '---\nAnswer the profiling request using the local mock provider.\n')
                            request(base, '/chat/' + name + '/agent', {'agent_md': md}, 'PUT', args.timeout)
                    return names
                names = prepare(0)
                time.sleep(args.settle_seconds)
                baseline = sampler.snapshot('baseline')
                result['baseline'] = baseline
                observed_peaks = []
                for wave in range(workload.rounds):
                    if wave:
                        names = prepare(wave)
                    request(mock, '/configure', dataclasses.asdict(workload), timeout=args.timeout)
                    sampler.phase = f'load-{wave}'
                    started = time.monotonic()
                    cpu_start = status(pid)['cpu_seconds']
                    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, http_count)) as pool:
                        # Admit the webhook before SSE readers occupy the HTTP
                        # pool, so the mixed workload overlaps both sources.
                        if hook_count:
                            request(base, '/profile-hook', {'wave': wave}, timeout=args.timeout)
                        futures = {pool.submit(stream, base, name, workload, args.timeout): name for name in names[:http_count]}
                        for future in concurrent.futures.as_completed(futures):
                            try:
                                latencies.append(future.result())
                            except Exception as error:
                                client_errors.append(dict(wave=wave, chat=futures[future],
                                    error=str(error), exception=type(error).__name__, traceback=traceback.format_exc()))
                    if hook_count:
                        def hooks_finished():
                            for name in names[http_count:]:
                                try:
                                    history = json.loads((state / 'chats' / (name + '.json')).read_text())
                                except (OSError, ValueError):
                                    return False
                                if not history or history[-1].get('role') != 'assistant' or len(history[-1].get('content', '').encode()) != workload.reply_bytes:
                                    return False
                                if any('error' in item.get('result', {}) for item in history if item.get('role') == 'tool_result'):
                                    raise RuntimeError('Hook tool failed')
                            return True
                        wait_for(hooks_finished, args.timeout, 'hook output persistence')
                    wait_for(lambda: request(mock, '/stats', timeout=args.timeout)['active'] == 0,
                             args.timeout, 'provider requests draining')
                    wait_for(lambda: not request(base, '/runs', timeout=args.timeout)['runs'], args.timeout, 'runtime idle')
                    stats = request(mock, '/stats', timeout=args.timeout)
                    expected = workload.concurrency * (4 if workload.tools else 1)
                    if stats['completed'] != expected or stats['disconnected']:
                        result['errors'].append(f'Wave {wave}: expected {expected} completed provider requests, got {stats}')
                    duration = time.monotonic() - started
                    cpu_used = status(pid)['cpu_seconds'] - cpu_start
                    observed_peaks.append(stats['peak'])
                    sampler.phase = f'idle-{wave}'
                    if workload.churn:
                        for name in names:
                            request(base, '/chat/' + name, method='DELETE', timeout=args.timeout)
                    time.sleep(args.settle_seconds)
                    idle = sampler.snapshot(f'idle-{wave}')
                    resources = None
                    try:
                        resources = request(base, '/diagnostics/resources', timeout=args.timeout)
                    except urllib.error.HTTPError as error:
                        if error.code != 404:
                            raise
                    waves.append(dict(wave=wave, seconds=duration, cpu_seconds=cpu_used,
                                      provider=stats, idle=idle, resources=resources))
                    if resources:
                        if resources['chat_mutexes'] or resources['hook_order_entries']:
                            result['errors'].append(f'Wave {wave}: idle registries retained owners: {resources}')
                        if workload.churn and (resources['sessions'] or resources['event_buses']):
                            result['errors'].append(f'Wave {wave}: deleted sessions retained runtime state: {resources}')
                        if (resources['event_replay_bytes'] > resources['event_buses'] * resources['completed_replay_byte_limit'] or
                            resources['event_replay_events'] > resources['event_buses'] * resources['completed_replay_event_limit']):
                            result['errors'].append(f'Wave {wave}: completed replay exceeded its budget: {resources}')
                    print(f"  {workload.name} wave {wave + 1}/{workload.rounds}: overlap {stats['peak']}/{workload.concurrency}, "
                          f"idle RSS {idle['status'].get('VmRSS', 0) / 1024:.1f} MiB", flush=True)
                sampler.finish()
                samples = sampler.samples
                end = sampler.snapshot('final')
                cpu_peaks = []
                for previous, current in zip(samples, samples[1:]):
                    if current['phase'].startswith('load-') and current['seconds'] > previous['seconds']:
                        cpu_peaks.append(100 * (current['cpu_seconds'] - previous['cpu_seconds']) /
                                         (current['seconds'] - previous['seconds']))
                active_seconds = sum(wave['seconds'] for wave in waves)
                cpu_seconds = sum(wave['cpu_seconds'] for wave in waves)
                retention = slope([(item['wave'], item['idle']['status'].get('VmRSS', 0)) for item in waves[2:]])
                warnings = []
                if min(observed_peaks) < workload.concurrency and workload.concurrency > 1:
                    warnings.append('Measured provider overlap is lower than requested concurrency; check transport/scheduling/hold-time.')
                if retention['kib_per_wave'] is not None and retention['kib_per_wave'] > args.growth_kib:
                    warnings.append('Idle RSS growth exceeds the investigation threshold; retention is not proof of a leak.')
                    if args.sanitized:
                        warnings.append('Sanitizer quarantine/shadow memory affects this slope; compare the native soak before investigating runtime retention.')
                if sampler.errors:
                    warnings.append('Sampling had errors; inspect sample_errors.')
                if client_errors:
                    result['errors'].append(f'{len(client_errors)} HTTP clients failed; inspect client_errors in result.json')
                delivered = workload.concurrency * workload.rounds - len(client_errors)
                result.update(startup=startup, baseline=baseline, final=end, waves=waves,
                    peak_maps=sampler.peak_maps, sample_errors=sampler.errors, client_errors=client_errors,
                    metrics=dict(peak_rss_kib=max(item.get('VmRSS', 0) for item in samples),
                                 high_water_rss_kib=max(item.get('VmHWM', 0) for item in samples),
                                 peak_tree_rss_kib=max(item['tree_rss_kib'] for item in samples),
                                 peak_virtual_kib=max(item.get('VmSize', 0) for item in samples),
                                 peak_threads=max(item.get('Threads', 0) for item in samples),
                                 cpu_seconds=cpu_seconds, average_cpu_percent=100 * cpu_seconds / active_seconds,
                                 total_cpu_seconds=end['status']['cpu_seconds'] - baseline['status']['cpu_seconds'],
                                 peak_cpu_percent=max(cpu_peaks, default=0),
                                 successful_turns=delivered, offered_turns=workload.concurrency * workload.rounds,
                                 admission_retries=sum(item['admission_retries'] for item in latencies),
                                 throughput_turns_per_second=delivered / active_seconds,
                                 latency_p50_seconds=percentile([x['seconds'] for x in latencies], .5),
                                 latency_p95_seconds=percentile([x['seconds'] for x in latencies], .95),
                                 first_text_p95_seconds=percentile([x['first_text_seconds'] for x in latencies], .95),
                                 measured_provider_overlap=max(observed_peaks), retention=retention), warnings=warnings)
                if samples:
                    with (output / 'samples.csv').open('w', newline='') as file:
                        writer = csv.DictWriter(file, fieldnames=sorted(set().union(*(item.keys() for item in samples))))
                        writer.writeheader()
                        writer.writerows(samples)
                (output / 'latencies.json').write_text(json.dumps(latencies, indent=2))
            except Exception as error:
                result['errors'].append(str(error))
                result['failure_traceback'] = traceback.format_exc()
            finally:
                if sampler:
                    sampler.finish()
                    samples = sampler.samples
                    if samples and 'metrics' not in result:
                        # A failed stress test is still a useful measurement.
                        result.update(partial=True, baseline=result.get('baseline', result.get('startup', {'status': samples[0]})),
                            final={'status': samples[-1]}, waves=waves, client_errors=client_errors,
                            peak_maps=sampler.peak_maps, sample_errors=sampler.errors,
                            metrics=dict(peak_rss_kib=max(x.get('VmRSS', 0) for x in samples),
                                         high_water_rss_kib=max(x.get('VmHWM', 0) for x in samples),
                                         peak_threads=max(x.get('Threads', 0) for x in samples),
                                         cpu_seconds=samples[-1]['cpu_seconds'] - samples[0]['cpu_seconds'],
                                         average_cpu_percent=None, latency_p95_seconds=None,
                                         measured_provider_overlap=max((w['provider']['peak'] for w in waves), default=0),
                                         retention={'kib_per_wave': None, 'r_squared': None}))
                    if samples and not (output / 'samples.csv').exists():
                        with (output / 'samples.csv').open('w', newline='') as file:
                            writer = csv.DictWriter(file, fieldnames=sorted(set().union(*(x.keys() for x in samples))))
                            writer.writeheader()
                            writer.writerows(samples)
                if runtime:
                    try:
                        result['runtime_exit_code'] = terminate(runtime, args.timeout, runtime_pid)
                        if result['runtime_exit_code'] != 0:
                            result['errors'].append(f"Runtime/profiler exit {result['runtime_exit_code']}; inspect logs")
                    except Exception as error:
                        result['errors'].append(str(error))
                if provider:
                    try:
                        terminate(provider, 10)
                    except Exception as error:
                        result['errors'].append(str(error))
    (output / 'result.json').write_text(json.dumps(result, indent=2))
    return result


def host_info(binary):
    info = dict(platform=sys.platform, kernel=os.uname().release, logical_cpus=os.cpu_count(),
                binary=str(binary), binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest(),
                python=sys.version, affinity_cpus=len(os.sched_getaffinity(0)))
    try:
        info['cpu_model'] = next(line.split(':', 1)[1].strip() for line in
                                 Path('/proc/cpuinfo').read_text().splitlines() if line.startswith('model name'))
    except (OSError, StopIteration):
        info['cpu_model'] = None
    info['malloc_arena_max_environment'] = os.environ.get('MALLOC_ARENA_MAX')
    info['glibc_tunables_environment'] = os.environ.get('GLIBC_TUNABLES')
    for name, file in [('meminfo', '/proc/meminfo'), ('cpu_quota', '/sys/fs/cgroup/cpu.max'),
                       ('memory_limit', '/sys/fs/cgroup/memory.max')]:
        try:
            info[name] = Path(file).read_text()
        except OSError:
            info[name] = None
    identity = git_metadata(HERE.parent)
    info['git_revision'] = identity['revision']
    info['git_dirty'] = None if identity['status'] is None else bool(identity['status'])
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=HERE.parent / 'nebula')
    parser.add_argument('--suite', choices=['smoke', 'full', 'leak', 'alloc', 'custom'], default='full')
    parser.add_argument('--tool', choices=['none', 'heaptrack', 'memcheck', 'callgrind', 'perf'], default='none')
    parser.add_argument('--sanitized', action='store_true')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--concurrency', type=int, default=100)
    parser.add_argument('--rounds', type=int)
    parser.add_argument('--mode', choices=['chat', 'hook', 'mixed'])
    parser.add_argument('--hooks', action='store_true')
    parser.add_argument('--tools', action='store_true')
    parser.add_argument('--context-bytes', type=int)
    parser.add_argument('--reply-bytes', type=int)
    parser.add_argument('--chunk-bytes', type=int)
    parser.add_argument('--chunk-delay', type=float)
    parser.add_argument('--reader-delay', type=float)
    parser.add_argument('--churn', action='store_true')
    parser.add_argument('--hold-seconds', type=float)
    parser.add_argument('--sample-seconds', type=float, default=.2)
    parser.add_argument('--settle-seconds', type=float, default=3.5)
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--growth-kib', type=float, default=1024)
    parser.add_argument('--malloc-arenas', type=int, help='glibc arena experiment; set only on the runtime process')
    args = parser.parse_args()
    if sys.platform != 'linux':
        parser.error('Linux /proc required; run inside WSL on Windows')
    args.binary = args.binary.resolve()
    if args.malloc_arenas is not None and not 1 <= args.malloc_arenas <= 256:
        parser.error('--malloc-arenas must be between 1 and 256')
    if not args.binary.is_file():
        parser.error('Build the agent binary first')
    if args.sanitized and b'__asan_init' not in args.binary.read_bytes():
        parser.error('--sanitized requires an AddressSanitizer-instrumented binary')
    if not 1 <= args.concurrency <= 1000 or args.sample_seconds <= 0 or args.settle_seconds < 0 or args.timeout <= 0:
        parser.error('Invalid concurrency or timing settings')
    for key in ('rounds', 'reply_bytes', 'context_bytes', 'chunk_bytes'):
        value = getattr(args, key)
        if value is not None and (value < 0 or (key != 'context_bytes' and value == 0)):
            parser.error('Invalid ' + key)
    for key in ('hold_seconds', 'chunk_delay', 'reader_delay', 'sample_seconds', 'settle_seconds', 'timeout', 'growth_kib'):
        value = getattr(args, key)
        if value is not None and (not math.isfinite(value) or value < 0):
            parser.error('Invalid ' + key)
    overrides = ('rounds', 'mode', 'context_bytes', 'reply_bytes', 'chunk_bytes',
                 'chunk_delay', 'reader_delay', 'hold_seconds')
    if args.suite != 'custom' and (any(getattr(args, key) is not None for key in overrides) or
                                   args.hooks or args.tools or args.churn or args.concurrency != 100):
        parser.error('Workload overrides require --suite custom; matrix suites have fixed scenarios')
    executable = {'heaptrack': 'heaptrack', 'memcheck': 'valgrind', 'callgrind': 'valgrind', 'perf': 'perf'}.get(args.tool)
    if executable and not shutil.which(executable):
        parser.error(f'Optional dependency missing: {executable}; see profiling/README.md')
    run_id = datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S-%f') + f'-{os.getpid()}'
    output = (args.output or HERE / 'results' / run_id).resolve()
    output.mkdir(parents=True, exist_ok=False)
    metadata = dict(created_at_utc=datetime.now(timezone.utc).isoformat(), host=host_info(args.binary),
                    arguments={key: str(value) if isinstance(value, Path) else value for key, value in vars(args).items()})
    (output / 'metadata.json').write_text(json.dumps(metadata, indent=2))
    workloads = plan(args.suite, args.concurrency)
    if args.suite == 'custom':
        for key in overrides:
            if getattr(args, key) is not None:
                setattr(workloads[0], key, getattr(args, key))
        workloads[0].hooks = args.hooks or workloads[0].mode != 'chat'
        workloads[0].tools = args.tools
        workloads[0].churn = args.churn
    results = []
    expected_hash = metadata['host']['binary_sha256']
    def unchanged():
        try:
            return hashlib.sha256(args.binary.read_bytes()).hexdigest() == expected_hash
        except OSError:
            return False
    try:
        for workload in workloads:
            target = output / workload.name
            if not unchanged():
                result = dict(workload=dataclasses.asdict(workload),
                              errors=['Binary changed during profiling; completed cases are retained, remaining cases were not run.'])
                target.mkdir(exist_ok=True)
                (target / 'result.json').write_text(json.dumps(result, indent=2))
                results.append(result)
                break
            print(f'Profiling {workload.name} ({workload.concurrency} agents, {workload.mode})', flush=True)
            result = execute(workload, args, target)
            changed = not unchanged()
            if changed:
                result['errors'].append('Binary changed during this scenario; measurements are invalid for comparison.')
                target.mkdir(exist_ok=True)
                (target / 'result.json').write_text(json.dumps(result, indent=2))
            results.append(result)
            if result['errors']:
                print('  FAILED: ' + '; '.join(result['errors']), file=sys.stderr, flush=True)
            if changed:
                break
    finally:
        (output / 'summary.json').write_text(json.dumps(dict(metadata=metadata, scenarios=results), indent=2))
        from report import write_report
        write_report(output)
        print('Report: ' + str(output / 'report.md'), flush=True)
    return 1 if any(item['errors'] for item in results) else 0


if __name__ == '__main__':
    raise SystemExit(main())
