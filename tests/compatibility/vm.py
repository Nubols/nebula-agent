#!/usr/bin/env python3
"""Run the same artifact on real guest kernels; QEMU tooling stays in Docker."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile

from run import HERE, ROOT, command, wait_for, start_provider


def run_guest(name, spec, artifact, image, output, disable_landlock):
    cache = output.parent / 'vm-images'
    cache.mkdir(exist_ok=True)
    disk = cache / (spec['sha256'] + '.img')
    if not disk.exists():
        command('curl', '--fail', '--location', '--retry', '2', '-o', str(disk) + '.tmp', spec['url'])
        temporary = Path(str(disk) + '.tmp')
        assert hashlib.sha256(temporary.read_bytes()).hexdigest() == spec['sha256']
        temporary.rename(disk)
    assert hashlib.sha256(disk.read_bytes()).hexdigest() == spec['sha256']
    with tempfile.TemporaryDirectory(prefix='nubols-kvm-') as directory:
        work = Path(directory)
        command('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                '-subj', '/CN=nubols-kernel-fixture', '-addext', 'subjectAltName=IP:10.0.2.2',
                '-keyout', str(work / 'tls-key.pem'), '-out', str(work / 'ca.pem'))
        (work / 'tls-key.pem').chmod(0o600)
        provider, _ = start_provider(str(work / 'ca.pem'), str(work / 'tls-key.pem'))
        helper = command('docker', 'run', '-d', '--rm', '--network', 'host', '--device', '/dev/kvm',
            '--user', f'{os.getuid()}:{os.getgid()}', '--group-add', str(os.stat('/dev/kvm').st_gid),
            '-v', f'{work}:/work', '-v', f'{disk.parent}:/images:ro', '-v', f'{artifact}:/artifact:ro',
            '-v', f'{HERE / "fixtures"}:/fixtures:ro', image, 'sleep', 'infinity').strip()
        try:
            command('docker', 'exec', '--user', '0', helper, 'useradd', '-M', '-o',
                    '-u', str(os.getuid()), '-g', '0', '-d', '/work', '-s', '/bin/bash', 'compat-runner')
            def tool(*args, timeout=300): return command('docker', 'exec', helper, *args, timeout=timeout)
            tool('ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', '/work/key')
            public = (work / 'key.pub').read_text().strip()
            (work / 'user-data').write_text('#cloud-config\nusers:\n  - name: tester\n'
                '    groups: [sudo]\n    sudo: ["ALL=(ALL) NOPASSWD:ALL"]\n    shell: /bin/bash\n'
                '    ssh_authorized_keys:\n      - ' + public + '\nssh_pwauth: false\ndisable_root: true\n')
            (work / 'meta-data').write_text('instance-id: nubols-compat\nlocal-hostname: nubols-compat\n')
            tool('genisoimage', '-quiet', '-output', '/work/seed.iso', '-volid', 'cidata', '-joliet', '-rock',
                 '/work/user-data', '/work/meta-data')
            tool('qemu-img', 'create', '-f', 'qcow2', '-F', 'qcow2', '-b', '/images/' + disk.name, '/work/disk.qcow2', '10G')
            with socket.socket() as sock:
                sock.bind(('127.0.0.1', 0)); port = sock.getsockname()[1]
            ssh_base = ['ssh', '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null',
                        '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=3', '-o', 'ServerAliveInterval=3',
                        '-o', 'ServerAliveCountMax=2', '-i', '/work/key', '-p', str(port), 'tester@127.0.0.1']

            def ssh(script, timeout=30): return tool(*ssh_base, script, timeout=timeout)
            command('docker', 'exec', '-d', helper, 'qemu-system-x86_64', '-enable-kvm', '-cpu', 'qemu64',
                    '-m', '1536', '-smp', '2', '-display', 'none', '-serial', 'file:/work/serial.log',
                    '-drive', 'file=/work/disk.qcow2,format=qcow2', '-drive', 'file=/work/seed.iso,format=raw,media=cdrom',
                    '-netdev', f'user,id=net0,hostfwd=tcp:127.0.0.1:{port}-:22', '-device', 'virtio-net-pci,netdev=net0')

            def ready():
                try: return ssh('true') == ''
                except (RuntimeError, subprocess.TimeoutExpired): return False
            wait_for(ready, name + ' SSH boot', seconds=180)
            ssh('sudo cloud-init status --wait', timeout=300)
            setup = ssh('sudo apt-get update && sudo apt-get install -y --no-install-recommends '
                        'bash git ca-certificates libcurl4 libssl3 libstdc++6 python3', timeout=300)
            (output / (name + '-packages.log')).write_text(setup)
            scp = ['scp', '-q', '-O', '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null',
                   '-i', '/work/key', '-P', str(port)]
            tool(*scp, '/artifact/nubols', '/fixtures/kernel.py', '/work/ca.pem', 'tester@127.0.0.1:/home/tester/')
            ssh('sudo cp /home/tester/ca.pem /usr/local/share/ca-certificates/nubols-fixture.crt && sudo update-ca-certificates')
            args = f'python3 /home/tester/kernel.py /home/tester/nubols https://10.0.2.2:{provider.server_port}/chat/completions '
            normal = json.loads(ssh(args + 'no', timeout=180).strip().splitlines()[-1])
            normal.update(target=name, image_sha256=spec['sha256'], status='passed')
            (output / (name + '-normal.json')).write_text(json.dumps(normal, indent=2) + '\n')
            results = [normal]
            if disable_landlock:
                ssh("printf '%s\n' 'GRUB_CMDLINE_LINUX=\"lsm=lockdown,yama,integrity,apparmor,bpf\"' "
                    '| sudo tee /etc/default/grub.d/99-nebula-compat.cfg >/dev/null && sudo update-grub')
                ssh('sudo shutdown -r +0 >/dev/null 2>&1')
                # Wait for the changed kernel command line, not merely a stale SSH session.
                def rebooted():
                    try: return 'lsm=lockdown,yama,integrity,apparmor,bpf' in ssh('cat /proc/cmdline')
                    except (RuntimeError, subprocess.TimeoutExpired): return False
                wait_for(rebooted, name + ' Landlock-disabled boot', seconds=180)
                unavailable = json.loads(ssh(args + 'yes', timeout=180).strip().splitlines()[-1])
                unavailable.update(target=name + '-without-landlock', image_sha256=spec['sha256'], status='passed')
                results.append(unavailable)
            expected = json.loads((artifact / 'manifest.json').read_text())['sha256']
            assert all(r['artifact_sha256'] == expected for r in results)
            return results
        finally:
            provider.shutdown(); provider.server_close()
            command('docker', 'rm', '-f', helper)
            if (work / 'serial.log').exists():
                (output / (name + '-serial.log')).write_bytes((work / 'serial.log').read_bytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--artifact', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--targets', nargs='+', default=['ubuntu-22.04', 'ubuntu-24.04'])
    parser.add_argument('--image', default='nubols-compat-vm:dev')
    args = parser.parse_args()
    artifact, output = args.artifact.resolve(), args.output.resolve()
    if ROOT == output or ROOT in output.parents: parser.error('Reports must be outside the repository')
    output.mkdir(parents=True, exist_ok=False)
    matrix = json.loads((HERE / 'matrix.json').read_text())
    results = []
    for name in args.targets:
        print('Booting', name, flush=True)
        try:
            results += run_guest(name, matrix['vms'][name], artifact, args.image, output, name == 'ubuntu-22.04')
        except Exception as error:
            results.append({'target': name, 'status': 'failed', 'error': str(error)})
        (output / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
        print(json.dumps(results[-1]), flush=True)
    return int(any(result['status'] != 'passed' for result in results))


if __name__ == '__main__':
    raise SystemExit(main())
