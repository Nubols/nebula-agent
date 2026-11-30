#!/usr/bin/env python3
"""Sample Linux/glibc allocator counters during an offline runtime workload."""
import argparse
import datetime
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--binary', default='./nebula')
parser.add_argument('--output', type=Path)
parser.add_argument('--cc', default='gcc')
args = parser.parse_args()
output = (args.output or ROOT / 'profiling/results' / (
    'heap-probe-' + datetime.datetime.now().strftime('%Y%m%d-%H%M%S'))).resolve()
output.mkdir(parents=True, exist_ok=False)
logs = output / 'allocator'
logs.mkdir()
probe = output / 'heap_probe.so'
subprocess.run([args.cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-shared', '-fPIC', str(ROOT / 'profiling/heap_probe.c'), '-pthread',
    '-o', str(probe)], check=True)
env = os.environ.copy()
env['LD_PRELOAD'] = str(probe) + (':' + env['LD_PRELOAD'] if env.get('LD_PRELOAD') else '')
env['PROFILE_HEAP_PROBE_DIR'] = str(logs)
print('Instrumented allocation attribution: adds a sampling thread; do not compare native CPU/RSS.', flush=True)
subprocess.run([sys.executable, str(ROOT / 'profiling/run.py'), '--binary', args.binary,
    '--suite', 'custom', '--concurrency', '25', '--reply-bytes', '524288',
    '--reader-delay', '.003', '--output', str(output / 'workload')],
    cwd=ROOT, env=env, check=True)
if not list(logs.glob('heap-*.csv')):
    raise SystemExit('No allocator samples: this Linux/glibc probe requires a binary named nebula.')
summary_path = output / 'workload/summary.json'
summary = json.loads(summary_path.read_text())
summary['metadata']['instrumentation'] = {
    'kind': 'glibc_heap_probe', 'sampling_thread': True,
    'interval_seconds': .25, 'native_performance_comparison': False}
summary_path.write_text(json.dumps(summary, indent=2))
print('Allocator samples:', logs)
