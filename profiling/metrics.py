"""Linux /proc sampling, with no third-party Python modules."""
import os
from pathlib import Path
import re
import threading
import time

TICKS = os.sysconf('SC_CLK_TCK')
MAP_HEADER = re.compile(r'^[0-9a-f]+-[0-9a-f]+\s')


def status(pid):
    values = {}
    for line in Path(f'/proc/{pid}/status').read_text().splitlines():
        key, _, value = line.partition(':')
        if key in ('VmRSS', 'VmHWM', 'VmSize', 'RssAnon', 'RssFile', 'RssShmem', 'VmSwap', 'Threads'):
            values[key] = int(value.split()[0])
    fields = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
    values['cpu_seconds'] = (int(fields[11]) + int(fields[12])) / TICKS
    values['reaped_child_cpu_seconds'] = (int(fields[13]) + int(fields[14])) / TICKS
    return values


def descendants(pid):
    found, pending = set(), [pid]
    while pending:
        parent = pending.pop()
        try:
            tasks = list(Path(f'/proc/{parent}/task').iterdir())
        except OSError:
            continue
        for task in tasks:
            try:
                children = [int(child) for child in (task / 'children').read_text().split()]
            except OSError:
                continue
            for child in children:
                if child not in found:
                    found.add(child)
                    pending.append(child)
    return found


def mappings(pid):
    raw = Path(f'/proc/{pid}/smaps').read_text()
    records, current = [], None
    for line in raw.splitlines():
        if MAP_HEADER.match(line):
            fields = line.split(None, 5)
            name = fields[5] if len(fields) == 6 else '[anonymous]'
            category = ('heap' if name == '[heap]' else 'stacks' if name.startswith('[stack')
                        else 'anonymous' if name == '[anonymous]' or name.startswith('[anon:')
                        else 'libraries' if '.so' in name else 'file' if name.startswith('/') else 'other')
            current = dict(name=name, category=category, address=fields[0], permissions=fields[1])
            records.append(current)
        elif current is not None:
            key, _, value = line.partition(':')
            if key in ('Size', 'Rss', 'Pss', 'Private_Dirty', 'Private_Clean', 'Swap'):
                current[key] = int(value.split()[0])
    categories = {}
    for record in records:
        target = categories.setdefault(record['category'], {})
        for key in ('Size', 'Rss', 'Pss', 'Private_Dirty', 'Private_Clean', 'Swap'):
            target[key] = target.get(key, 0) + record.get(key, 0)
    return dict(categories_kib=categories,
                largest_rss_mappings=sorted(records, key=lambda item: item.get('Rss', 0), reverse=True)[:20],
                total_pss_kib=sum(item.get('Pss', 0) for item in records)), raw


class Sampler:
    def __init__(self, pid, output, interval=0.1):
        self.pid, self.output, self.interval = pid, output, interval
        self.samples, self.errors = [], []
        self.phase = 'baseline'
        self.stop = threading.Event()
        self.lock = threading.Lock()
        self.origin = time.monotonic()
        self.peak_rss = -1
        self.peak_maps = None
        self.children = set()
        self.children_checked = 0
        self.thread = threading.Thread(target=self.loop, daemon=True)
        self.thread.start()

    def sample(self):
        item = status(self.pid)
        item['seconds'] = time.monotonic() - self.origin
        item['phase'] = self.phase
        children = []
        # Walking every worker thread's children file is relatively expensive.
        # Root CPU/RSS are sampled every interval; discover children once/second.
        if time.monotonic() - self.children_checked >= 1:
            self.children = descendants(self.pid)
            self.children_checked = time.monotonic()
        for child in self.children:
            try:
                children.append(status(child))
            except OSError:
                pass
        item['child_processes'] = len(children)
        item['tree_rss_kib'] = item.get('VmRSS', 0) + sum(child.get('VmRSS', 0) for child in children)
        item['tree_cpu_seconds'] = (item['cpu_seconds'] + item['reaped_child_cpu_seconds'] +
                                   sum(child['cpu_seconds'] + child['reaped_child_cpu_seconds'] for child in children))
        with self.lock:
            self.samples.append(item)
        if item.get('VmRSS', 0) > self.peak_rss:
            self.peak_rss = item.get('VmRSS', 0)
            self.peak_maps, raw = mappings(self.pid)
            (self.output / 'peak.smaps.txt').write_text(raw)
        return item

    def loop(self):
        while not self.stop.is_set():
            try:
                self.sample()
            except (OSError, ValueError) as error:
                self.errors.append(str(error))
            self.stop.wait(self.interval)

    def snapshot(self, name):
        summary, raw = mappings(self.pid)
        (self.output / f'{name}.smaps.txt').write_text(raw)
        return dict(status=status(self.pid), maps=summary)

    def finish(self):
        self.stop.set()
        self.thread.join(timeout=10)


def slope(points):
    """KiB/wave least-squares slope and R², after callers exclude warm-up."""
    if len(points) < 3:
        return dict(kib_per_wave=None, r_squared=None)
    mean_x = sum(x for x, _ in points) / len(points)
    mean_y = sum(y for _, y in points) / len(points)
    xx = sum((x - mean_x) ** 2 for x, _ in points)
    xy = sum((x - mean_x) * (y - mean_y) for x, y in points)
    yy = sum((y - mean_y) ** 2 for _, y in points)
    return dict(kib_per_wave=xy / xx if xx else 0,
                r_squared=xy * xy / (xx * yy) if xx and yy else 0)
