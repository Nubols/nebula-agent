#!/usr/bin/env python3
"""NUBOLS_CREDENTIAL_HELPER keeps saved API keys out of NUBOLS_DIR/oauth."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

binary = str(Path(sys.argv[1]).resolve())

with tempfile.TemporaryDirectory(prefix="nubols-helper-") as directory:
    root = Path(directory)
    vault, state = root / "vault", root / "state"
    vault.mkdir()
    state.mkdir()
    (state / "config.json").write_text("{}")
    helper = root / "helper"
    log = root / "helper.log"
    # A stand-in keychain: one file per name, and a log of what Nubols asked.
    helper.write_text(f"""#!/usr/bin/python3
import sys
from pathlib import Path
action, name = sys.argv[1:]
path = Path({str(vault)!r}) / name.replace("/", "_")
with open({str(log)!r}, "a") as stream:
    stream.write(action + " " + name + "\\n")
if action == "get":
    sys.exit(0 if path.exists() and print(path.read_text(), end="") is None else 1)
if action == "store":
    path.write_text(sys.stdin.read())
if action == "erase":
    path.unlink(missing_ok=True)
""")
    helper.chmod(0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith("NUBOLS_")}
    env.update(HOME=directory, NUBOLS_MODELS_FETCH="0", NUBOLS_CREDENTIAL_HELPER=str(helper),
               NUBOLS_OPENROUTER_BASE_URL="http://127.0.0.1:1/api/v1", NUBOLS_OLLAMA_BASE_URL="http://127.0.0.1:1/v1",
               NUBOLS_OPENCODE_GO_BASE_URL="http://127.0.0.1:1")
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    process = subprocess.Popen([binary, "--serve", "--workspace", root, "--nubols-dir", state],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               env={**env, "NUBOLS_HTTP_TOKEN": "t", "NUBOLS_HTTP_PORT": str(port)})
    try:
        def request(path, data=None, method=None):
            return urllib.request.urlopen(urllib.request.Request(
                f"http://127.0.0.1:{port}{path}", data=data, method=method,
                headers={"Authorization": "Bearer t", "Content-Type": "application/json"}), timeout=10)
        for _ in range(100):
            try:
                with request("/health/ready"):
                    break
            except OSError:
                time.sleep(0.05)
        for provider in ("openrouter", "firecrawl"):
            with request(f"/auth/{provider}", json.dumps({"api_key": f"{provider}-secret"}).encode()) as response:
                assert json.load(response)["stored"], provider
            assert (vault / f"nubols_{provider}").read_text() == f"{provider}-secret"
            assert not (state / "oauth" / f"{provider}.json").exists(), "no file copy beside the keychain"
            with request(f"/auth/{provider}") as response:
                status = json.load(response)
                assert status["authenticated"] and status["stored"], status
        # The key reached the helper on stdin only, never as an argument.
        assert "secret" not in log.read_text(), log.read_text()
        with request("/auth/openrouter", method="DELETE"):
            pass
        assert not (vault / "nubols_openrouter").exists()
    finally:
        process.terminate()
        process.wait(timeout=10)

    # Doctor reports the keychain key as saved with /auth.
    proc = subprocess.run([binary, "--doctor", "--output", "json", "--nubols-dir", state, "--workspace", root],
                          env=env, text=True, capture_output=True, timeout=30)
    checks = {c["name"]: c for c in json.loads(proc.stdout)["checks"]}
    assert checks["Web search (Firecrawl)"]["detail"] == "key saved with /auth", checks["Web search (Firecrawl)"]
    assert "firecrawl-secret" not in proc.stdout

    # A key saved to a file before the helper was configured still works.
    (state / "oauth").mkdir(exist_ok=True)
    (state / "oauth" / "opencode-go.json").write_text(json.dumps({"api_key": "old-file-key"}))
    os.chmod(state / "oauth" / "opencode-go.json", 0o600)
    proc = subprocess.run([binary, "--doctor", "--output", "json", "--nubols-dir", state, "--workspace", root],
                          env=env, text=True, capture_output=True, timeout=30)
    checks = {c["name"]: c for c in json.loads(proc.stdout)["checks"]}
    assert checks["OpenCode Go"]["detail"] == "key saved with /auth", checks["OpenCode Go"]

print("PASS: credential helper keeps saved keys in the keychain")
