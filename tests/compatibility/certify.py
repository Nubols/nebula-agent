#!/usr/bin/env python3
"""Require complete, matching evidence before promoting a Linux candidate."""
import argparse
import hashlib
import json
from pathlib import Path

from artifact import inspect
from run import HERE, ROOT


def read(path):
    return json.loads(path.read_text())


def qualify(release, userlands, kernels, installer):
    matrix = read(HERE / 'matrix.json')
    manifest = read(release / 'artifact/manifest.json')
    summary = read(release / 'release.json')
    sha = manifest['sha256']
    assert not summary['dirty'] and not manifest['version']['build']['dirty'], 'Dirty source is not releasable'
    assert summary['source_revision'] == manifest['version']['build']['revision']
    assert summary['artifact_sha256'] == sha
    assert manifest['build']['matrix_sha256'] == hashlib.sha256((HERE / 'matrix.json').read_bytes()).hexdigest()
    actual = inspect(str(release / 'artifact/nubols'), matrix)
    assert actual['sha256'] == sha
    for field in ('version', 'api_version', 'build'):
        assert actual['version'][field] == manifest['version'][field]
    archive = release / ('v' + summary['version']) / 'nubols-linux-x86_64.tar.gz'
    assert hashlib.sha256(archive.read_bytes()).hexdigest() == summary['archive_sha256']
    expected = set(matrix['targets'])
    assert len(userlands) == len(expected) and {r['target'] for r in userlands} == expected, 'Incomplete distro matrix'
    common = {'no-helper-startup', 'tls-rejection-and-trust', 'streamed-file-and-bash-tools', 'http-auth',
              'durable-resume', 'legacy-session-resume', 'cancellation-and-process-cleanup',
              'settings-preserved', 'installer-install-run-uninstall'}
    for result in userlands:
        assert result['status'] == 'passed' and result['artifact_sha256'] == sha
        assert result['image'] == matrix['targets'][result['target']]['image']
        assert common <= set(result['checks']), 'Incomplete runtime checks'
    expected = set(matrix['vms']) | {'ubuntu-22.04-without-landlock'}
    assert len(kernels) == len(expected) and {r['target'] for r in kernels} == expected, 'Incomplete kernel matrix'
    for result in kernels:
        assert result['status'] == 'passed' and result['artifact_sha256'] == sha
        disabled = result['target'].endswith('-without-landlock')
        base = result['target'].removesuffix('-without-landlock')
        assert result['image_sha256'] == matrix['vms'][base]['sha256']
        required = {'inotify-hook', 'real-pty-startup-and-exit', 'signal-cancellation-and-owned-process-cleanup'}
        required.add('landlock-unavailable-fails-closed' if disabled else 'landlock-write-confinement-and-outside-reads')
        assert required <= set(result['checks']), 'Incomplete guest checks'
        assert result['landlock_abi'] < 1 if disabled else result['landlock_abi'] >= 1
    assert installer['status'] == 'passed' and installer['artifact_sha256'] == sha
    assert installer['previous'] != installer['version'] == summary['version']
    assert {'clean-install', 'reinstall', 'user-data-preserved', 'corrupt-download', 'missing-release',
            'interrupted-install-and-recovery', 'unsafe-prefix-refused', 'upgrade', 'rollback',
            'retained-session-after-upgrade-and-rollback', 'uninstall-preserves-state'} <= set(installer['checks'])
    return {**summary, 'status': 'qualified-not-published',
            'userlands': userlands, 'kernels': kernels, 'installer': installer}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('release', 'userlands', 'kernels', 'installer', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if output == ROOT or ROOT in output.parents: parser.error('Certificate must be outside the repository')
    result = qualify(args.release.resolve(), read(args.userlands), read(args.kernels), read(args.installer))
    output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({k: result[k] for k in ('status', 'version', 'artifact_sha256', 'source_revision')}))


if __name__ == '__main__':
    main()
