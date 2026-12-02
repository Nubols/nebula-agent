#!/usr/bin/env python3
"""nubols update: runs the embedded installer for its own installation, reuses
the recorded release hosting, and refuses binaries it did not install."""
import functools
import hashlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('package_release', ROOT / 'scripts/package-release.py')
package_release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package_release)
binary = Path(sys.argv[1]).resolve()
version = json.loads(subprocess.check_output([str(binary), '--version']))['version']


class Quiet(SimpleHTTPRequestHandler):
    def log_message(self, *_):
        pass


with tempfile.TemporaryDirectory(prefix='nubols-update-') as directory:
    root = Path(directory)
    web, home, prefix = root / 'web', root / 'home', root / 'prefix'
    home.mkdir()
    package_release.package(binary, {}, web, version, 'nubols-linux-x86_64.tar.gz', 0)
    server = ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Quiet, directory=str(web)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f'http://127.0.0.1:{server.server_port}'
    env = {k: v for k, v in os.environ.items() if not k.startswith('NUBOLS_')}
    env['HOME'] = str(home)

    def run(*command, code=0):
        result = subprocess.run([str(c) for c in command], env=env, text=True, capture_output=True, timeout=60)
        assert result.returncode == code, (command, result.returncode, result.stdout, result.stderr)
        return result

    # Default installs configure shell startup once, including homes with spaces.
    for shell, login in [("/bin/bash", ".profile"), ("/bin/bash", ".bash_profile"),
                         ("/bin/zsh", ".zprofile")]:
        path_home = root / ("path home " + login)
        path_home.mkdir()
        if login == ".bash_profile":
            (path_home / login).write_text("# existing startup\n")
        path_env = {**env, "HOME": str(path_home), "SHELL": shell, "PATH": "/usr/bin:/bin"}
        command = ["sh", str(ROOT / "scripts/install.sh"), "--base-url", base]
        result = subprocess.run(command, env=path_env, capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, result.stderr
        startup = path_home / login
        assert startup.exists(), (shell, login, result.stdout)
        contents = startup.read_text()
        # A reinstall never duplicates startup entries.
        result = subprocess.run(command, env=path_env, capture_output=True, text=True, timeout=30)
        assert result.returncode == 0 and startup.read_text() == contents
        lookup = subprocess.check_output(["/bin/sh", "-c", '. "$1"; . "$1"; command -v nubols',
                                          "test", str(startup)], env=path_env, text=True).strip()
        assert lookup == str(path_home / ".local/bin/nubols"), lookup
        if shell.endswith("bash"):
            assert (path_home / ".bashrc").read_text() == contents or login == ".bash_profile"
        else:
            assert (path_home / ".zshrc").read_text() == contents
    # A PATH already containing ~/.local/bin needs no configuration changes.
    path_home = root / "already-configured"
    path_home.mkdir()
    path_env = {**env, "HOME": str(path_home), "SHELL": "/bin/bash",
                "PATH": str(path_home / ".local/bin") + ":/usr/bin:/bin"}
    result = subprocess.run(["sh", str(ROOT / "scripts/install.sh"), "--base-url", base],
                            env=path_env, capture_output=True, text=True, timeout=30)
    assert result.returncode == 0 and not (path_home / ".profile").exists()

    installed = prefix / 'bin/nubols'
    assert f'Installed Nubols {version}' in run('sh', ROOT / 'scripts/install.sh', '--prefix', prefix, '--base-url', base).stdout
    assert (prefix / 'lib/nubols/release-base').read_text().strip() == base
    assert (prefix / 'lib/nubols/install-method').read_text().strip() == 'prebuilt'
    before = hashlib.sha256(installed.read_bytes()).hexdigest()

    # No --base-url: the update uses the hosting recorded at install time.
    assert f'Nubols {version} is up to date' in run(installed, 'update', '--check').stdout
    assert 'already up to date' in run(installed, 'update').stdout
    (web / 'latest.txt').write_text('9.9.9\n')
    assert f'Update available: {version} -> 9.9.9' in run(installed, 'update', '--check').stdout
    assert 'Release 9.9.9 was not found' in run(installed, 'update', code=1).stderr
    assert hashlib.sha256(installed.read_bytes()).hexdigest() == before, 'A failed update changed the installation'
    assert 'No previous version' in run(installed, 'update', '--rollback', code=1).stderr

    assert 'not installed by the Nubols installer' in run(binary, 'update', code=1).stderr
    assert 'unknown option for update' in run(installed, 'update', '--uninstall', code=2).stderr
    assert '--version requires a value' in run(installed, 'update', '--version', code=2).stderr
    assert 'nubols update --from-source' in run(installed, 'update', '--help').stdout
    server.shutdown()
print('update command: ok')
