"""Readable report and standalone SVG traces, using only the standard library."""
import csv
import json
from pathlib import Path
import sys


def plot(path, samples, divisor=1024, label='Runtime RSS (MiB)'):
    if not samples:
        return
    width, height, left, top = 960, 360, 70, 30
    duration = max(float(row['seconds']) for row in samples) or 1
    maximum = max(float(row.get('VmRSS', 0)) / divisor for row in samples) or 1
    points = ' '.join(f"{left + 850 * float(row['seconds']) / duration:.1f},"
                      f"{top + 270 * (1 - float(row.get('VmRSS', 0)) / divisor / maximum):.1f}" for row in samples)
    path.write_text(f'''<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">
<rect width="100%" height="100%" fill="#fafafa"/>
<g font-family="sans-serif" font-size="13" fill="#333">
<text x="10" y="20">{label}</text><text x="15" y="{top + 5}">{maximum:.1f}</text>
<text x="40" y="{top + 270}">0</text><text x="{left}" y="330">0 s</text>
<text x="850" y="330">{duration:.1f} s</text></g>
<path d="M{left},{top} V{top+270} H920" fill="none" stroke="#aaa"/>
<polyline points="{points}" fill="none" stroke="#2776b8" stroke-width="2"/>
</svg>''')


def fmt(value, precision=2):
    return '—' if value is None else f'{value:.{precision}f}'


def write_report(output):
    output = Path(output)
    doc = json.loads((output / 'summary.json').read_text())
    lines = ['# Agent profiling report', '',
             'CPU: 100% means one fully used logical core. RAM is runtime RSS; Python processes are excluded. '
             'Peak uses the kernel high-water mark when available; traces and mapping snapshots are sampled.', '',
             '| Workload | Requested / measured overlap | Baseline / kernel peak / idle MiB | Peak threads | CPU seconds / avg % | p95 latency s | Idle slope KiB/wave |',
             '| --- | --- | --- | --- | --- | --- | --- |']
    arguments = doc.get('metadata', {}).get('arguments', {})
    if arguments.get('sanitized'):
        lines[2:2] = ['**Instrumented build: AddressSanitizer/UBSan.** RSS includes sanitizer shadow memory and quarantine; '
                      'compare native runs for performance and retention.', '']
    elif arguments.get('tool', 'none') != 'none':
        lines[2:2] = [f"**Instrumented profiler: {arguments['tool']}.** Compare the native suite for performance.", '']
    for result in doc['scenarios']:
        workload, metrics = result['workload'], result.get('metrics')
        name = workload['name']
        if not metrics:
            lines.append(f'| {name} | FAILED | — | — | — | — | — |')
            continue
        baseline = result['baseline']['status'].get('VmRSS', 0) / 1024
        idle = result['final']['status'].get('VmRSS', 0) / 1024
        peak = metrics.get('high_water_rss_kib', metrics['peak_rss_kib']) / 1024
        label = name + (' (FAILED)' if result['errors'] else '')
        lines.append(f"| [{label}]({name}/result.json) | {workload['concurrency']} / {metrics['measured_provider_overlap']} | "
                     f"{baseline:.1f} / {peak:.1f} / {idle:.1f} | {metrics['peak_threads']} | "
                     f"{metrics['cpu_seconds']:.2f} / {fmt(metrics['average_cpu_percent'], 1)} | "
                     f"{fmt(metrics['latency_p95_seconds'])} | {fmt(metrics['retention']['kib_per_wave'])} |")
    lines += ['', '## Memory attribution', '',
              'These are Linux mapping categories, not C++ object ownership. Anonymous mappings include allocator arenas and worker stacks. '
              'Use Heaptrack for allocation call stacks and LSan/Memcheck for leaks. Virtual size is reserved address space, not resident RAM. '
              'Mapping snapshots describe the highest sampled RSS, which can be below the kernel high-water mark.', '']
    for result in doc['scenarios']:
        name = result['workload']['name']
        lines += [f'### {name}', '']
        if result.get('metrics', {}).get('admission_retries'):
            lines.append(f"- Explicit pre-turn admission rejections retried: {result['metrics']['admission_retries']}. "
                         "These are separate from transport failures and actual provider overlap.")
        for error in result['errors']:
            lines.append('- FAILURE: ' + error)
        for warning in result.get('warnings', []):
            lines.append('- ' + warning)
        if result.get('partial'):
            lines.append('- Measurements are partial because this scenario failed; inspect the failure traceback.')
        maps = result.get('peak_maps')
        if maps:
            lines += ['', '| Mapping category | RSS MiB | PSS MiB | Private dirty MiB | Reserved MiB |',
                      '| --- | --- | --- | --- | --- |']
            for category, values in maps['categories_kib'].items():
                lines.append(f"| {category} | {values.get('Rss', 0)/1024:.2f} | {values.get('Pss', 0)/1024:.2f} | "
                             f"{values.get('Private_Dirty', 0)/1024:.2f} | {values.get('Size', 0)/1024:.2f} |")
        csv_path = output / name / 'samples.csv'
        if csv_path.exists():
            with csv_path.open() as file:
                samples = list(csv.DictReader(file))
            plot(output / name / 'rss.svg', samples)
            cpu = []
            for previous, current in zip(samples, samples[1:]):
                elapsed = float(current['seconds']) - float(previous['seconds'])
                if elapsed > 0:
                    cpu.append(dict(seconds=current['seconds'], VmRSS=100 *
                        (float(current['cpu_seconds']) - float(previous['cpu_seconds'])) / elapsed))
            plot(output / name / 'cpu.svg', cpu, divisor=1, label='Runtime CPU (%)')
            lines += ['', f'![Runtime RSS trace]({name}/rss.svg)',
                      f'![Runtime CPU trace]({name}/cpu.svg)', '']
    lines += ['', '## Interpretation', '',
              '- Reuse waves reset bounded histories after every idle period; churn waves delete sessions and use new IDs.',
              '- Slope excludes two warm-up waves. Rising RSS is a retention signal; glibc arenas, thread caches and reachable registries can retain memory without an unreachable leak.',
              '- Actual overlap is counted at the provider. Client concurrency may exceed the HTTP pool capacity.',
              '- Hook-only runs have no HTTP-client latency value. Their wave duration and throughput remain in JSON.',
              '- Instrumented profiler results are for attribution and correctness; compare performance with the uninstrumented suite.',
              '- Baseline, per-wave idle, peak maps, raw smaps and CSV samples are available beside each result.', '']
    (output / 'report.md').write_text('\n'.join(lines))


if __name__ == '__main__':
    write_report(Path(sys.argv[1]))
