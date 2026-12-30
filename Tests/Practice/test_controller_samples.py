"""Run with python3 Tests/Practice/test_controller_samples.py. No ROM required."""
from collections import Counter
import struct
import unittest
from unittest.mock import patch

import controller_samples as samples


class InputSamples(unittest.TestCase):
    def test_player_and_game_boundaries(self):
        # Each port has one analog game and one digital game. Both use
        # analog input in the menus. Only the digital player does a DJC.
        krec = bytearray(b"KRC1" + bytes(264) + struct.pack("<I", 2) + bytes(128))
        krec += b"\x12\0\0"  # one poll of input delay
        frames = []
        for game in (1, 2):
            for i in range(48):
                words = bytearray()
                fighters = []
                for port in (0, 1):
                    digital = port == game-1
                    x = 80
                    if i < 14 or (not digital and i < 28):
                        x = i+8
                    if 30 <= i <= 38:
                        x = 0
                    words += struct.pack("<bbH", 0, x, samples.A if i == 32 else 0)
                    action = samples.NAIR if 33 <= i <= 40 else 0
                    if digital and i == 32:
                        action = 0x18
                    hit = int(i >= 35)
                    fighters.append((1, 1, samples.YOSHI, 4, action, 1, 0, 0, 0, hit*12, hit, 0, 0, 1))
                krec += b"\x12\x08\0" + words
                if i >= 14:
                    frames.append((1+(game-1)*48+i, game, fighters))
        stats, gaps, jumps = Counter(), Counter(), Counter()
        with patch.object(samples, "indexed_fighters", return_value=frames):
            samples.measure(None, stats, gaps, jumps, krec)
        self.assertEqual(stats["games"], 2)
        self.assertEqual(stats["excluded"], 2)
        self.assertEqual(stats["aerials"], 2)
        self.assertEqual(stats["connected"], 2)
        self.assertEqual(gaps, {9: 2})
        self.assertFalse(jumps)

    def test_intervals_across_commands(self):
        presses = [(0, 80, samples.A), (0, 80, 0x10), (0, 0, 0), (0, 0, 0),
                   (0, 0, 0), (0, 80, 0x10), (0, -80, 0x10), (0, -80, 0)]
        counts = Counter()
        samples.movement(presses, 0, len(presses), counts)
        self.assertEqual(counts["repeat", 4], 1)
        self.assertEqual(counts["different", 1], 1)
        self.assertEqual(counts["release", 3], 1)
        self.assertEqual(counts["cross", 1], 1)

    def test_meter_restarts_and_multihits(self):
        actor = samples.Fighter(1, 1, 1, 4, 0xc0, 1, 0, 0, 0, 0, 0, 0, 0, 0)
        user = {i: actor for i in range(11)}
        target = {i: actor._replace(hits=hits, damage=percent) for i, (hits, percent) in
                  enumerate([(0, 0), (1, 4), (2, 8), (0, 8), (1, 10), (1, 10), (2, 12),
                             (0, 12), (1, 16), (1, 16), (2, 18)])}
        user[5] = actor._replace(action=0xd4)
        user[6] = user[5]
        user[9] = actor._replace(damage=4)
        self.assertEqual(list(samples.hit_sequences(user, target)), [[1, 2], [4, 6]])
        stats, segments = Counter(), []
        samples.measure_sequences(user, target, [(0, 0, 0)] * 11, stats, segments)
        self.assertEqual(stats["sequences"], 2)
        self.assertEqual(stats["followups"], 1)
        self.assertEqual(segments, [[0, 0]])

    def test_direction_and_release(self):
        right, left, up = (80, 0, 0), (-80, 0, 0), (0, 80, 0)
        press = (0, 0, samples.A)
        self.assertTrue(samples.reversal(right, left))
        self.assertFalse(samples.reversal(right, (-32, 0, 0)))
        self.assertFalse(samples.reversal(right, up))
        self.assertEqual(samples.release([right, press, right], 1), 1)
        self.assertIsNone(samples.release([right, press, left], 1))
        self.assertIsNone(samples.release([right, press, up, right], 1))
        self.assertIsNone(samples.release([right, press, right], 1, {0, 1}))


if __name__ == "__main__":
    unittest.main()
