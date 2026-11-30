#!/usr/bin/env python3
"""Exercise table colors, cell wrapping and UTF-8 through a real terminal."""
from collections import Counter
import os, pty, fcntl, termios, struct, subprocess, sys, select, time, re, unicodedata
binary = os.path.abspath(sys.argv[1])
for columns, no_color in [(80, False), (20, False), (8, False), (20, True)]:
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 40, columns, 0, 0))
    env = dict(os.environ, TERM='xterm-256color')
    env.pop('NO_COLOR', None)
    if no_color: env['NO_COLOR'] = '1'
    process = subprocess.Popen([binary, 'table'], stdin=slave, stdout=slave, stderr=slave, env=env)
    os.close(slave)
    output = bytearray()
    deadline = time.monotonic() + 5
    try:
        while time.monotonic() < deadline:
            if select.select([master], [], [], .05)[0]:
                try: output.extend(os.read(master, 65536))
                except OSError: break
            elif process.poll() is not None: break
        assert process.wait(timeout=2) == 0
    finally:
        if process.poll() is None: process.kill(); process.wait()
        os.close(master)
    text = output.decode('utf-8')
    plain = re.sub(r'\x1b\[[0-?]*[ -/]*[@-~]', '', text).replace('\r', '')
    for line in plain.splitlines():
        width = sum(0 if unicodedata.combining(ch) else 2 if unicodedata.east_asian_width(ch) in 'WF' else 1 for ch in line)
        assert width <= columns - 1, (columns, repr(line), width)
    compact = re.sub(r'\s+', '', plain)
    expected = 'NameSizeTypeAGENTS.md14.6KBMarkdown界界.cc370BSource nebula5.3MBBinary'.replace(' ', '')
    if columns == 8: expected += 'NameSizeType' * 3 + ':' * 9
    assert Counter(compact) == Counter(expected), (columns, compact)
    if no_color: assert '\x1b' not in text
    else:
        assert '\x1b[38;5;110m' in text and '\x1b[48;5;235m' in text
        assert re.search(r'\x1b\[0m\r+\n', text), 'row background resets before newline'
    assert '|---|' not in plain and not plain.startswith('  ')
print('PASS: PTY table colors, NO_COLOR, narrow cell wrapping and UTF-8 preservation')
