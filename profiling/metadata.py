"""Source identity for developer benchmarks, including Git-free archives."""
from pathlib import Path
import subprocess


def git_metadata(root):
    root = Path(root).resolve()
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=root, text=True,
                                       stderr=subprocess.DEVNULL)
    try:
        # An archive inside another checkout must not claim its parent's revision.
        if Path(git("rev-parse", "--show-toplevel").strip()).resolve() != root:
            return {"revision": "unknown", "status": None}
        return {"revision": git("rev-parse", "HEAD").strip(),
                "status": git("status", "--porcelain").rstrip("\n")}
    except (OSError, subprocess.CalledProcessError):
        return {"revision": "unknown", "status": None}
