#!/usr/bin/env python3
"""Check source and header dependencies, core output, and adapter execution."""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEBT = ROOT / "tests/architecture_debt.json"
CORE = {"agent", "runtime", "session", "config", "hooks", "tools",
        "remote", "security", "auth"}
EXTENSIONS = {".h", ".hh", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx"}

def violations(root=ROOT):
    found = set()
    for folder in ("include", "src"):
        for path in (root / folder).rglob("*"):
            if path.suffix not in EXTENSIONS:
                continue
            relative = path.relative_to(root)
            subsystem = relative.parts[1]
            neutral = subsystem in CORE or (
                subsystem == "nebulad" and path.name != "main.cc")
            text = path.read_text()
            for dependency in re.findall(
                    r'^\s*#\s*include\s*["<]([^">]+)[">]', text, re.M):
                target = dependency.split("/")[0]
                forbidden = (
                    neutral and target in {"tui", "http"} or
                    subsystem in CORE - {"hooks"} and target in {"hooks", "nebulad"} or
                    subsystem == "http" and target == "tui")
                # OAuth owns a loopback callback listener; it does not import
                # the Runtime API adapter. Other neutral modules cannot host it.
                if (neutral and dependency == "httplib.h" and
                        relative.as_posix() != "src/auth/codex_auth.cc"):
                    forbidden = True
                if forbidden:
                    found.add(f"{relative.as_posix()}: include {dependency}")
            if neutral:
                for output in ("std::cout", "std::cerr", "std::clog"):
                    if output in text:
                        found.add(f"{relative.as_posix()}: {output}")
                if re.search(r'(?<!\w)(?:std::)?(?:printf|puts|putchar)\s*\(', text):
                    found.add(f"{relative.as_posix()}: terminal stdio")
                if re.search(r'\bfprintf\s*\(\s*(?:stdout|stderr)\b', text):
                    found.add(f"{relative.as_posix()}: terminal stdio")
                if re.search(r'\bf(?:puts|putc)\s*\([^;]*,\s*(?:stdout|stderr)\s*\)', text):
                    found.add(f"{relative.as_posix()}: terminal stdio")
                if re.search(r'\\(?:033|x1[bB]|e)\[', text):
                    found.add(f"{relative.as_posix()}: terminal escape")
            # Operating-system specifics live only in src/platform/<os>/ behind
            # include/platform/ (vendored third-party headers are exempt).
            if subsystem != "platform" and path.name not in {"json.hpp", "httplib.h"}:
                if re.search(r'^\s*#\s*if.*\b(?:__linux__|__APPLE__|_WIN32|__MACH__)\b', text, re.M):
                    found.add(f"{relative.as_posix()}: OS check outside platform")
                for header in re.findall(r'^\s*#\s*include\s*<((?:linux|mach-o|sys/(?:inotify|prctl|syscall|epoll))[^>]*)>', text, re.M):
                    found.add(f"{relative.as_posix()}: include <{header}> outside platform")
            if subsystem in {"tui", "http", "nebulad", "hooks", "tools"}:
                if re.search(r'\brun_turn\s*\(', text):
                    found.add(f"{relative.as_posix()}: direct run_turn")
    return found

if __name__ == "__main__":
    actual = violations()
    allowed = set(json.loads(DEBT.read_text()))
    added, stale = actual - allowed, allowed - actual
    if added or stale:
        for item in sorted(added): print("Forbidden dependency:", item)
        for item in sorted(stale): print("Remove resolved migration debt:", item)
        raise SystemExit(1)
    print(f"PASS: architecture boundaries ({len(allowed)} explicitly tracked migration dependencies)")
