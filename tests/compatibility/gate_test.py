#!/usr/bin/env python3
"""Ensure partial or mismatched evidence cannot qualify a release."""
import argparse
import copy
import json
from pathlib import Path

from certify import qualify

parser = argparse.ArgumentParser(description=__doc__)
for name in ('release', 'userlands', 'kernels', 'installer'):
    parser.add_argument('--' + name, type=Path, required=True)
args = parser.parse_args()
data = [json.loads(p.read_text()) for p in (args.userlands, args.kernels, args.installer)]
qualify(args.release.resolve(), *data)
cases = []
for index in (0, 1):
    case = copy.deepcopy(data)
    case[index].pop()
    cases.append(case)
    case = copy.deepcopy(data)
    case[index][0]['artifact_sha256'] = '0' * 64
    cases.append(case)
    case = copy.deepcopy(data)
    case[index][0]['checks'] = []
    cases.append(case)
case = copy.deepcopy(data)
case[2]['previous'] = case[2]['version']
cases.append(case)
case = copy.deepcopy(data)
case[2]['checks'].remove('retained-session-after-upgrade-and-rollback')
cases.append(case)
for case in cases:
    try:
        qualify(args.release.resolve(), *case)
    except AssertionError:
        continue
    raise AssertionError('Incomplete or mismatched evidence was accepted')
print(f'PASS: complete evidence accepted; {len(cases)} invalid evidence sets rejected')
