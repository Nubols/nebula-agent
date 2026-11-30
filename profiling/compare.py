#!/usr/bin/env python3
"""Compare native runs with matching workloads, settings and machine capacity."""
import argparse
import json
from pathlib import Path


def load(path):
    path = Path(path)
    return json.loads((path / 'summary.json' if path.is_dir() else path).read_text())


def compare(baseline, current):
    failures, rows = [], []
    old_meta, new_meta = baseline['metadata'], current['metadata']
    for metadata in (old_meta, new_meta):
        args = metadata['arguments']
        if metadata.get('instrumentation', {}).get('native_performance_comparison') is False:
            failures.append('Instrumented allocation probes cannot pass native performance comparisons.')
        if args['tool'] != 'none' or args['sanitized']:
            failures.append('Performance comparison requires uninstrumented native runs.')
    for key in ('platform', 'logical_cpus', 'affinity_cpus', 'cpu_quota', 'memory_limit', 'cpu_model',
                'malloc_arena_max_environment', 'glibc_tunables_environment'):
        if old_meta['host'].get(key) != new_meta['host'].get(key):
            failures.append(f'Incomparable machine setting: {key}')
    for key in ('sample_seconds', 'settle_seconds', 'timeout', 'malloc_arenas'):
        if old_meta['arguments'].get(key) != new_meta['arguments'].get(key):
            failures.append(f'Incomparable measurement setting: {key}')
    old = {item['workload']['name']: item for item in baseline['scenarios']}
    new = {item['workload']['name']: item for item in current['scenarios']}
    if not old or old.keys() != new.keys():
        failures.append('Scenario names must match exactly and must not be empty.')
    for name in sorted(old.keys() & new.keys()):
        before, after = old[name], new[name]
        if before['workload'] != after['workload']:
            failures.append(f'{name}: workload settings differ.')
            continue
        if before.get('errors') or after.get('errors') or before.get('partial') or after.get('partial'):
            failures.append(f'{name}: failed or partial runs cannot pass regression checks.')
            continue
        a, b = before['metrics'], after['metrics']
        overlaps_a = [wave['provider']['peak'] for wave in before['waves']]
        overlaps_b = [wave['provider']['peak'] for wave in after['waves']]
        if not overlaps_a or not overlaps_b or min(overlaps_b) < min(overlaps_a):
            failures.append(f'{name}: minimum measured provider overlap decreased.')
        checks = [
            ('peak RSS KiB', a.get('high_water_rss_kib', a['peak_rss_kib']),
             b.get('high_water_rss_kib', b['peak_rss_kib']), 1.25, 8192),
            ('final idle RSS KiB', before['waves'][-1]['idle']['status']['VmRSS'],
             after['waves'][-1]['idle']['status']['VmRSS'], 1.25, 8192),
            ('agent CPU seconds', a['cpu_seconds'], b['cpu_seconds'], 1.5, .25),
            ('p95 latency seconds', a.get('latency_p95_seconds'), b.get('latency_p95_seconds'), 1.5, .5)
        ]
        for metric, previous, value, factor, margin in checks:
            if previous is None and value is None:
                continue  # hook-only workloads do not have HTTP latency
            if previous is None or value is None:
                failures.append(f'{name}: missing {metric}.')
                continue
            limit = previous * factor + margin
            rows.append(dict(scenario=name, metric=metric, baseline=previous, current=value, limit=limit))
            if value > limit:
                failures.append(f'{name}: {metric} {value:.3f} exceeds {limit:.3f}.')
        retention = b.get('retention', {}).get('kib_per_wave')
        if retention is not None and retention > 1024:
            failures.append(f'{name}: idle retention exceeds 1 MiB/wave; investigate before accepting baseline.')
    return dict(passed=not failures, failures=failures, checks=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('current', type=Path)
    args = parser.parse_args()
    result = compare(load(args.baseline), load(args.current))
    output = args.current if args.current.is_dir() else args.current.parent
    (output / 'comparison.json').write_text(json.dumps(result, indent=2))
    lines = ['# Native performance comparison', '',
             'PASS' if result['passed'] else 'FAIL', '',
             '| Scenario | Metric | Baseline | Current | Allowed maximum |',
             '| --- | --- | ---: | ---: | ---: |']
    for row in result['checks']:
        lines.append(f"| {row['scenario']} | {row['metric']} | {row['baseline']:.3f} | {row['current']:.3f} | {row['limit']:.3f} |")
    lines += ['', *('- ' + message for message in result['failures'])]
    (output / 'comparison.md').write_text('\n'.join(lines) + '\n')
    print('\n'.join(result['failures']) or 'PASS: native memory, CPU, latency and measured-overlap budgets')
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
