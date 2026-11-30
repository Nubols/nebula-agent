import concurrent.futures
import copy
import io
import json
import os
import platform
from pathlib import Path
import tempfile
import subprocess
import sys
import threading
import unittest
from unittest.mock import patch
import urllib.error
import urllib.request

from metrics import mappings, slope, status
from mock_provider import Server
from report import write_report
from run import percentile, request, stream, Workload, main
from compare import compare


class ProfilingTests(unittest.TestCase):
    def test_binary_changes_invalidate_a_profile(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'binary'
            binary.write_bytes(b'initial')
            output = Path(directory) / 'results'
            def changed(workload, args, target):
                binary.write_bytes(b'rebuilt')
                return dict(workload=workload.__dict__, errors=[])
            with patch('sys.argv', ['run.py', '--binary', str(binary), '--suite', 'smoke', '--output', str(output)]), \
                 patch('run.execute', side_effect=changed):
                self.assertEqual(main(), 1)
            summary = json.loads((output / 'summary.json').read_text())
            self.assertEqual(len(summary['scenarios']), 1)
            self.assertIn('Binary changed', summary['scenarios'][0]['errors'][0])

    def test_only_explicit_pre_turn_admission_is_retried(self):
        def rejected(reason='runtime_overloaded', delay='0'):
            return urllib.error.HTTPError('http://localhost/chat/test', 503, 'busy',
                {'Retry-After': delay}, io.BytesIO(json.dumps({'error': reason}).encode()))
        wire = b'data: {"type":"text","content":"xxxx"}\n\ndata: [DONE]\n\n'
        workload = Workload('test', reply_bytes=4)
        with patch('run.urllib.request.urlopen', side_effect=[rejected(), io.BytesIO(wire)]) as opened:
            delivered = stream('http://localhost', 'test', workload, 2)
            self.assertEqual(delivered['admission_retries'], 1)
            self.assertEqual(opened.call_count, 2)
        for error in (rejected('arbitrary_failure'), rejected(delay='3'), ConnectionResetError('reset')):
            with patch('run.urllib.request.urlopen', side_effect=error) as opened:
                with self.assertRaises((urllib.error.HTTPError, ConnectionResetError)):
                    stream('http://localhost', 'test', workload, 2)
                self.assertEqual(opened.call_count, 1)

    def test_comparison_rejects_regressions_and_incomparable_runs(self):
        scenario = dict(workload=dict(name='test', concurrency=4), errors=[],
            waves=[dict(provider=dict(peak=4), idle=dict(status=dict(VmRSS=16000)))],
            metrics=dict(peak_rss_kib=20000, cpu_seconds=1,
                         latency_p95_seconds=1, retention=dict(kib_per_wave=0)))
        baseline = dict(metadata=dict(host=dict(platform='linux', logical_cpus=8, affinity_cpus=8),
                        arguments=dict(tool='none', sanitized=False, sample_seconds=.2,
                                       settle_seconds=3.5, timeout=180)), scenarios=[scenario])
        self.assertTrue(compare(baseline, copy.deepcopy(baseline))['passed'])
        for field, value in [('peak_rss_kib', 100000), ('cpu_seconds', 5),
                             ('latency_p95_seconds', 5)]:
            current = copy.deepcopy(baseline)
            current['scenarios'][0]['metrics'][field] = value
            self.assertFalse(compare(baseline, current)['passed'])
        current = copy.deepcopy(baseline)
        current['scenarios'][0]['waves'][0]['provider']['peak'] = 2
        self.assertFalse(compare(baseline, current)['passed'])
        current = copy.deepcopy(baseline)
        current['metadata']['arguments']['sanitized'] = True
        self.assertFalse(compare(baseline, current)['passed'])
        for target in ('baseline', 'current'):
            old, current = copy.deepcopy(baseline), copy.deepcopy(baseline)
            measured = old if target == 'baseline' else current
            measured['metadata']['instrumentation'] = {
                'kind': 'glibc_heap_probe', 'sampling_thread': True,
                'native_performance_comparison': False}
            result = compare(old, current)
            self.assertFalse(result['passed'])
            self.assertTrue(any('Instrumented allocation probes' in error
                                for error in result['failures']))
        current = copy.deepcopy(baseline)
        current['scenarios'][0]['workload']['concurrency'] = 2
        self.assertFalse(compare(baseline, current)['passed'])

    def test_failed_stress_run_preserves_samples(self):
        binary = os.environ.get('PROFILE_TEST_BINARY')
        if not binary:
            self.skipTest('Use make profile-test for the real runtime failure check')
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'results'
            process = subprocess.run([sys.executable, str(Path(__file__).parent.resolve() / 'run.py'),
                '--binary', binary, '--suite', 'custom', '--concurrency', '1', '--hold-seconds', '2',
                '--settle-seconds', '.1', '--sample-seconds', '.05', '--timeout', '.5', '--output', str(output)],
                capture_output=True, text=True, timeout=30)
            self.assertNotEqual(process.returncode, 0)
            result = json.loads((output / 'custom' / 'result.json').read_text())
            self.assertTrue(result['errors'])
            self.assertTrue(result['partial'])
            self.assertGreater(result['metrics']['peak_rss_kib'], 0)
            self.assertTrue((output / 'custom' / 'samples.csv').exists())
            self.assertTrue((output / 'custom' / 'rss.svg').exists())

    def test_runtime_does_not_inherit_launch_directory_config(self):
        binary = os.environ.get('PROFILE_TEST_BINARY')
        if not binary:
            self.skipTest('Use make profile-test for the real runtime isolation check')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / '.nebula').mkdir()
            # This must not override the benchmark provider or authentication.
            (root / '.nebula' / 'config.json').write_text(json.dumps({
                'url': 'http://127.0.0.1:1/agent', 'http_token': 'poisoned-config', 'provider': 'mock'}))
            output = root / 'results'
            process = subprocess.run([sys.executable, str(Path(__file__).parent.resolve() / 'run.py'),
                '--binary', binary, '--suite', 'custom', '--concurrency', '2', '--hold-seconds', '.1',
                '--settle-seconds', '.1', '--timeout', '10', '--output', str(output)],
                cwd=root, capture_output=True, text=True, timeout=30)
            self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
            result = json.loads((output / 'custom' / 'result.json').read_text())
            self.assertEqual(result['waves'][0]['provider']['completed'], 2)
            self.assertEqual(result['runtime_exit_code'], 0)

    def test_retention_regression(self):
        increasing = slope([(0, 1024), (1, 1536), (2, 2048), (3, 2560)])
        self.assertEqual(increasing['kib_per_wave'], 512)
        self.assertEqual(increasing['r_squared'], 1)
        self.assertEqual(slope([(0, 20), (1, 20), (2, 20)])['kib_per_wave'], 0)
        self.assertIsNone(slope([(0, 20), (1, 40)])['kib_per_wave'])
        self.assertEqual(percentile([1, 2, 3, 4], .95), 4)

    def test_runtime_allocator_policy_honors_explicit_settings(self):
        if platform.libc_ver()[0] != 'glibc':
            self.skipTest('glibc allocator policy; other platforms retain their defaults')
        binary = os.environ.get('PROFILE_TEST_BINARY')
        if not binary:
            self.skipTest('Use make profile-test for allocator policy checks')
        for option in ('default', 'environment', 'tunables'):
            with self.subTest(option=option), tempfile.TemporaryDirectory() as directory:
                environment = os.environ.copy()
                environment.pop('MALLOC_ARENA_MAX', None)
                environment.pop('GLIBC_TUNABLES', None)
                if option == 'tunables':
                    environment['GLIBC_TUNABLES'] = 'glibc.malloc.arena_max=2'
                command = [sys.executable, str(Path(__file__).parent.resolve() / 'run.py'),
                    '--binary', binary, '--suite', 'custom', '--concurrency', '1',
                    '--hold-seconds', '.05', '--settle-seconds', '.1', '--timeout', '10',
                    '--output', directory + '/results']
                if option == 'environment':
                    command += ['--malloc-arenas', '2']
                process = subprocess.run(command, env=environment, capture_output=True,
                                         text=True, timeout=30)
                self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
                result = json.loads((Path(directory) / 'results/custom/result.json').read_text())
                allocator = result['waves'][0]['resources']['allocator']
                self.assertEqual(allocator['policy'],
                                 'nebula_default' if option == 'default' else 'environment')
                self.assertEqual(allocator['configured_arena_limit'], 8 if option == 'default' else 0)
                if allocator['statistics_supported']:
                    self.assertEqual(allocator['arena_bytes'],
                                     allocator['arena_used_bytes'] + allocator['arena_free_bytes'])

    def test_process_memory_accounting(self):
        current = status(os.getpid())
        self.assertGreater(current['VmRSS'], 0)
        self.assertGreaterEqual(current['VmSize'], current['VmRSS'])
        summary, raw = mappings(os.getpid())
        self.assertIn('Rss:', raw)
        self.assertEqual(summary['total_pss_kib'],
                         sum(category.get('Pss', 0) for category in summary['categories_kib'].values()))
        self.assertIn('anonymous', summary['categories_kib'])

    def test_mock_overlap_and_tool_protocol(self):
        server = Server(('127.0.0.1', 0))
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        base = f'http://127.0.0.1:{server.server_port}'

        def answer(messages):
            body = json.dumps({'messages': messages}).encode()
            with urllib.request.urlopen(urllib.request.Request(base + '/agent', data=body), timeout=3) as response:
                return response.read().decode()
        try:
            request(base, '/configure', dict(hold_seconds=.2, reply_bytes=37, chunk_bytes=7))
            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                answers = list(pool.map(answer, [[{'role': 'user', 'content': 'a'}], [{'role': 'user', 'content': 'b'}]]))
            for result in answers:
                events = [json.loads(line[6:]) for line in result.splitlines()
                          if line.startswith('data: {')]
                self.assertEqual(sum(len(event['content']) for event in events), 37)
                self.assertIn('data: [DONE]', result)
            stats = request(base, '/stats')
            self.assertEqual(stats['peak'], 2)
            self.assertEqual(stats['completed'], 2)
            request(base, '/configure', dict(hold_seconds=0, reply_bytes=5, tools=True))
            history = [{'role': 'user', 'content': 'tools'}]
            for name in ('list_files', 'read_file', 'bash'):
                event = json.loads(answer(history).splitlines()[0][6:])
                self.assertEqual(event['name'], name)
                history += [{'role': 'tool_result', 'result': {'ok': True}}]
            self.assertIn('xxxxx', answer(history))
        finally:
            server.shutdown()
            server.server_close()
            worker.join()

    def test_failed_run_is_visible_in_report(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'summary.json').write_text(json.dumps({'scenarios': [
                {'workload': {'name': 'broken'}, 'errors': ['provider failed']}]}))
            write_report(root)
            text = (root / 'report.md').read_text()
            self.assertIn('FAILED', text)
            self.assertIn('provider failed', text)


if __name__ == '__main__':
    unittest.main()
