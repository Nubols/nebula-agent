import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from tui_history_memory import usage

class TuiHistoryBenchmarkTests(unittest.TestCase):
    def test_attribution_fixture_keeps_identical_totals(self):
        plain=usage(7,False); rich=usage(7,True)
        attribution=rich.pop('attribution')
        self.assertEqual(plain,rich)
        self.assertEqual(len(attribution['items']),16)
        self.assertEqual(len(usage(1,True)['attribution']['items']),4)

    def test_real_pty_records_usage_and_full_tool_results(self):
        root=Path(__file__).resolve().parent.parent
        binary=os.getenv('PROFILE_TEST_BINARY',str(root/'nubols'))
        if not Path(binary).exists(): self.skipTest('build nubols first')
        with tempfile.TemporaryDirectory() as temp:
            output=Path(temp)/'run'
            subprocess.run(['python3',str(root/'profiling/tui_history_memory.py'),'--binary',binary,
                '--rounds','2','--repeats','1','--settle','.05','--scenarios','large-tools-attribution',
                '--output',str(output)],cwd=root,check=True,timeout=30,stdout=subprocess.DEVNULL)
            result=json.loads((output/'summary.json').read_text())['scenarios'][0]
            self.assertEqual(result['requests'],4)
            if result['storage_version']>=1:
                self.assertEqual(result['sizes']['attribution_bytes_per_log'],0)
                self.assertLess(result['sizes']['usage_log'],100)
            else:
                self.assertGreater(result['sizes']['usage_log'],100)
                self.assertGreater(result['sizes']['attribution_bytes_per_log'],100)
            self.assertGreater(result['sizes']['chat_file_bytes'],32768)
            self.assertTrue((output/'report.md').exists())

    def test_bounded_cycles_both_adapters(self):
        root=Path(__file__).resolve().parent.parent
        binary=os.getenv('PROFILE_TEST_BINARY',str(root/'nubols'))
        if not Path(binary).exists(): self.skipTest('build nubols first')
        for mode in ('tui','http'):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as temp:
                output=Path(temp)/'run'
                subprocess.run(['python3',str(root/'profiling/tui_history_memory.py'),'--binary',binary,
                    '--mode',mode,'--tool-mode','mixed','--reply-bytes','4096','--cycles','2','--rounds','2','--repeats','1','--settle','.5',
                    '--scenarios','large-tools-attribution','--output',str(output)],cwd=root,
                    check=True,timeout=30,stdout=subprocess.DEVNULL)
                result=json.loads((output/'summary.json').read_text())['scenarios'][0]
                self.assertEqual(result['requests'],8)
                self.assertEqual(len(result['cycles']),2)
                self.assertEqual(result['cycles'][0]['sizes']['chat_file_bytes'],result['cycles'][1]['sizes']['chat_file_bytes'])
                self.assertEqual(result['cycles'][0]['sizes']['attribution_bytes_per_log'],result['cycles'][1]['sizes']['attribution_bytes_per_log'])
                if mode=='http':
                    self.assertEqual(result['cycles'][-1]['after_release']['resources']['sessions'],0)
