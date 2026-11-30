"""Task prompts and independent black-box graders."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

FIXTURES = Path(__file__).resolve().parent / "fixtures"
TASKS = {
    "empty-average": (
        ("stats.py",),
        "Fix the failing empty-input regression in this project. The documented "
        "average() contract should hold for empty and nonempty inputs. Keep the "
        "existing tests unchanged and run them before you finish.",
    ),
    "csv-units": (
        ("cli.py", "formatting.py", "README.md"),
        "Add --unit {seconds,milliseconds} to the duration CSV CLI. Keep seconds "
        "as the default and preserve its exact output. Milliseconds should "
        "multiply each input by 1000, use two decimal places, and label the "
        "column milliseconds. Put unit conversion in formatting.py and document "
        "both modes with an example in README.md. Keep the existing tests unchanged.",
    ),
    "build-order": (
        ("Makefile",),
        "Diagnose why make test fails from a clean checkout and fix the build in "
        "the Makefile. Keep the C sources unchanged. Changes to greeting.c or "
        "greeting.h should cause the executable to be rebuilt. Verify make test "
        "and run make clean before you finish.",
    ),
}


def snapshot(root):
    entries = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.is_symlink() or not (path.is_dir() or path.is_file()):
            entries[name] = ("special",)
        elif path.is_dir():
            entries[name] = ("dir",)
        else:
            entries[name] = ("file", path.stat().st_mode & 0o777, path.read_bytes())
    return entries


def run_checks(name, work, log):
    env = {"PATH": os.defpath, "HOME": str(work), "LC_ALL": "C",
           "PYTHONDONTWRITEBYTECODE": "1"}

    def command(*args, expected=0):
        result = subprocess.run(args, cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=15)
        with log.open("a") as stream:
            stream.write(f"{args!r} => {result.returncode}\n{result.stdout}\n")
        if result.returncode != expected:
            raise ValueError(f"{args[0]} exited {result.returncode}; expected {expected}")
        return result.stdout

    def equal(actual, expected):
        if actual != expected:
            raise ValueError(f"expected {expected!r}, got {actual!r}")

    if name == "empty-average":
        command(sys.executable, "-B", "test_stats.py")
        command(sys.executable, "-B", "-c",
                "from stats import average; "
                "assert average(()) is None; "
                "assert average((-3, 2)) == -0.5; "
                "assert average([0]) == 0")
    elif name == "csv-units":
        command(sys.executable, "-B", "test_defaults.py")
        cli = (sys.executable, "-B", "cli.py")
        equal(command(*cli, "--unit", "seconds", "-0.25", "0"), "seconds\n-0.25\n0.00\n")
        equal(command(*cli, "--unit", "milliseconds", "-0.25", "0", "0.001"),
              "milliseconds\n-250.00\n0.00\n1.00\n")
        command(*cli, "--unit", "minutes", "1", expected=2)
        readme = (work / "README.md").read_text().lower()
        if not all(text in readme for text in ("--unit", "seconds", "milliseconds")):
            raise ValueError("README must document the unit option")
    else:
        command("make", "test")
        command("make", "-q", "greeting")
        for filename in ("greeting.c", "greeting.h"):
            with (work / filename).open("a") as stream:
                stream.write("\n")
            future = (work / "greeting").stat().st_mtime_ns + 1_000_000
            os.utime(work / filename, ns=(future, future))
            command("make", "-q", "greeting", expected=1)
            command("make", "test")
        command("make", "clean")
        if (work / "greeting").exists():
            raise ValueError("make clean left the executable")


def grade(name, workspace, log):
    before = snapshot(FIXTURES / name)
    after = snapshot(workspace)
    allowed, _ = TASKS[name]
    # edit_file retains empty lock inodes beside the files it edits.
    locks = [f".{path}.lock" for path in allowed
             if after.get(f".{path}.lock") == ("file", 0o600, b"")]
    changed = sorted(path for path in before.keys() | after.keys()
                     if path not in locks and before.get(path) != after.get(path))
    unexpected = [path for path in changed if path not in allowed]
    for path in allowed:
        if after.get(path, ())[:2] != before[path][:2]:
            unexpected.append(path)
    if unexpected:
        return {"passed": False, "changed": changed,
                "error": f"unexpected changes: {', '.join(sorted(set(unexpected)))}"}
    result = {"passed": False, "changed": changed, "edit_locks": locks}
    try:
        with tempfile.TemporaryDirectory(prefix="nebula-grade-") as temporary:
            work = Path(temporary) / "work"
            shutil.copytree(workspace, work)
            run_checks(name, work, log)
        missing = sorted(set(allowed) - set(changed))
        if missing:
            raise ValueError(f"requested file changes missing: {', '.join(missing)}")
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        result["error"] = str(error)
    else:
        result["passed"] = True
    return result
