import unittest

from tools.verify import read_trials, summarize


class Trials(unittest.TestCase):
    def test_counts(self):
        self.assertEqual(summarize(read_trials()), {
            "solo": [438, 412, 417], "concurrent": [384, 313, 394]})

    def test_bad_samples(self):
        for index, field, value in [(0, "changes", "0" * 539), (0, "video_us", "100"),
                                    (1, "final_frame", "695"), (1, "video_us", "0")]:
            with self.subTest(field=field, index=index):
                rows = read_trials()
                rows[index][field] = value
                with self.assertRaises(ValueError):
                    summarize(rows)

    def test_missing_or_duplicate_run(self):
        rows = read_trials()
        for bad in [rows[:-1], rows + [rows[0]]]:
            with self.assertRaises(ValueError):
                summarize(bad)
