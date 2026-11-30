import contextlib
import copy
import io
import json
from pathlib import Path
import tempfile
import unittest
from check_reliability_soak import check

class ReliabilitySoakChecks(unittest.TestCase):
    def results(self, mode):
        return {"scenarios":[{"mode":mode,"scenario":scenario,"repeat":repeat,
            "rounds":20,"tool_mode":"mixed","reply_bytes":2048,"sampler_errors":[],
            "peak_rss_kib":8192,"cycles":[{"after_release":{"status":{"VmRSS":4096,"Threads":2}}} for _ in range(6)]}
            for scenario in ("small-tools","large-tools") for repeat in (1,2)]}
    def run_check(self, tweak=None):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            docs = [self.results("tui"),self.results("http")]
            if tweak: tweak(docs)
            paths = []
            for index,doc in enumerate(docs):
                path = root/str(index); path.mkdir()
                (path/"summary.json").write_text(json.dumps(doc)); paths.append(path)
            with contextlib.redirect_stdout(io.StringIO()): check(paths)
    def test_stable_workloads_pass(self): self.run_check()
    def test_detects_gradual_retention_below_spread_limit(self):
        def leak(docs):
            for index,cycle in enumerate(docs[0]["scenarios"][0]["cycles"][2:]):
                cycle["after_release"]["status"]["VmRSS"] += index*1000
        with self.assertRaisesRegex(AssertionError,"RSS rises"):
            self.run_check(leak)
    def test_detects_surviving_threads(self):
        with self.assertRaisesRegex(AssertionError,"thread count grows"):
            self.run_check(lambda docs: docs[1]["scenarios"][0]["cycles"][-1]["after_release"]["status"].update(Threads=10))
    def test_missing_mode_cannot_pass(self):
        with self.assertRaisesRegex(AssertionError,"both real PTY"):
            self.run_check(lambda docs: docs.__setitem__(1,copy.deepcopy(docs[0])))
