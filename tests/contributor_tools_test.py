#!/usr/bin/env python3
"""Contributor formatting checks fail clearly and keep CI diagnostics bounded."""
import contextlib
import importlib.util
import io
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("contributor_tools", Path(__file__).resolve().parents[1] / "scripts/contributor-tools.py")
tools = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tools)


class FormattingTests(unittest.TestCase):
    def test_missing_style_does_not_run_formatter(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(tools, "ROOT", Path(directory)), patch.object(tools, "tool") as executable, patch("sys.argv", ["contributor-tools.py", "format-check"]):
            with self.assertRaisesRegex(RuntimeError, "Missing .clang-format"):
                tools.main()
            executable.assert_not_called()

    def test_clean_file_uses_explicit_repository_style(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "source.cc").write_bytes(b"int x;\n")
            with patch.object(tools, "ROOT", root), patch.object(tools.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, b"int x;\n", b"")) as run, contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(tools.check_format("clang-format-18", ["source.cc"]), 0)
                self.assertIn("--style=file:" + str(root / ".clang-format"), run.call_args.args[0])

    def test_many_changed_files_have_bounded_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            names = [f"source-{i}.cc" for i in range(100)]
            for name in names:
                (root / name).write_bytes(b"int  x;\n")
            output = io.StringIO()
            with patch.object(tools, "ROOT", root), patch.object(tools.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, b"int x;\n", b"")), contextlib.redirect_stderr(output):
                self.assertEqual(tools.check_format("clang-format-18", names), 1)
            self.assertIn("100 file(s)", output.getvalue())
            self.assertIn("60 more files", output.getvalue())
            self.assertLess(len(output.getvalue().splitlines()), 45)

    def test_formatter_errors_are_bounded_and_fail(self):
        output = io.StringIO()
        failure = subprocess.CompletedProcess([], 1, b"", b"error\n" * 1000)
        with patch.object(tools.subprocess, "run", return_value=failure), contextlib.redirect_stderr(output):
            self.assertEqual(tools.check_format("clang-format-18", ["source.cc"]), 1)
        self.assertLessEqual(len(output.getvalue().splitlines()), 21)


if __name__ == "__main__":
    unittest.main()
