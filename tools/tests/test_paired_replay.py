"""Check pairing and outcome guards without needing a game or private data."""
import copy
import importlib.util
from pathlib import Path
import unittest

TOOLS = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('paired_replay', TOOLS / 'paired_replay.py')
paired = importlib.util.module_from_spec(spec)
spec.loader.exec_module(paired)


def observation(elapsed):
    result = dict.fromkeys(paired.IDENTITY, 1)
    result.update(faulted=False, flow={'stepped_cells': 11, 'stepped_regions': 3, 'per_frame': {'direct_solves': 1}})
    for name in paired.FIELDS:
        result[name] = {'mean': elapsed, 'p95': elapsed * 2}
    return result


class PairedReplayTests(unittest.TestCase):
    def test_order_statistic(self):
        self.assertIsNone(paired.median_interval(range(5)))
        self.assertEqual(paired.median_interval(range(6)), [0, 5])
        self.assertEqual(paired.median_interval(reversed(range(16))), [3, 12])

    def test_ratios_are_paired(self):
        rows = [(observation(a), observation(b)) for a, b in [(10, 5), (100, 110), (50, 25)]]
        for metric in paired.summarize(rows).values():
            self.assertEqual(metric['faster_pairs'], 2)
            self.assertEqual(metric['paired_reduction_percent'], 50)
            self.assertIsNone(metric['median_interval_95'])

    def test_guard_allows_timing_changes(self):
        paired.check(observation(9), observation(10))
        for key in (*paired.IDENTITY, 'faulted'):
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                paired.check({**observation(9), key: 2}, observation(10))

    def test_work_and_timing_checks(self):
        original = observation(10)
        for field, key in [('flow', 'per_frame'), ('flow', 'stepped_cells'), ('flow', 'stepped_regions'),
                           ('owner_ms', 'mean'), ('replay_wall_ms', 'p95')]:
            changed = copy.deepcopy(original)
            changed[field][key] = float('nan')
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                paired.check(changed, original)
