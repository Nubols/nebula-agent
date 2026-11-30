import unittest

from stats import average


class AverageTest(unittest.TestCase):
    def test_regular_values(self):
        self.assertEqual(average([2, 5, 8]), 5)

    def test_empty_input(self):
        self.assertIsNone(average([]))


if __name__ == "__main__":
    unittest.main()
