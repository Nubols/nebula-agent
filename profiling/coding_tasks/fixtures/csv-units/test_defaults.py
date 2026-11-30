import subprocess
import sys
import unittest


class DefaultExportTest(unittest.TestCase):
    def test_seconds_output(self):
        output = subprocess.check_output([sys.executable, "cli.py", "1", "0.125"], text=True)
        self.assertEqual(output, "seconds\n1.00\n0.12\n")


if __name__ == "__main__":
    unittest.main()
