"""Coverage audit for the Toolbox, HFS and OS trap table (issue #67)."""
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import config, survey, traps  # noqa: E402
from tests.test_library import game_dir  # noqa: E402

BIT_TRAPS = {
    0xA858: "BitAnd",
    0xA859: "BitXOr",
    0xA85A: "BitNot",
    0xA85B: "BitOr",
    0xA85C: "BitShift",
    0xA867: "LongMul",
}

MATH_TRAPS = {
    0xA818: "FixATan2",
    0xA83F: "Long2Fix",
    0xA840: "Fix2Long",
    0xA841: "Fix2Frac",
    0xA842: "Frac2Fix",
    0xA843: "Fix2X",
    0xA844: "X2Fix",
    0xA845: "Frac2X",
    0xA846: "X2Frac",
    0xA847: "FracCos",
    0xA848: "FracSin",
    0xA849: "FracSqrt",
    0xA84A: "FracMul",
    0xA84B: "FracDiv",
    0xA84D: "FixDiv",
    0xA868: "FixMul",
    0xA86C: "FixRound",
}

PACKING_TRAPS = {
    0xA8CF: "PackBits",
    0xA8D0: "UnpackBits",
}

UTILITY_IMPORTS = {
    "BitAnd", "BitXOr", "BitNot", "BitOr", "BitShift", "LongMul",
    "BitTst", "BitSet", "BitClr", "FixRatio", "HiWord", "LoWord",
    "FixATan2", "Long2Fix", "Fix2Long", "Fix2Frac", "Frac2Fix",
    "Fix2X", "X2Fix", "Frac2X", "X2Frac", "FracCos", "FracSin",
    "FracSqrt", "FracMul", "FracDiv", "FixDiv", "FixMul", "FixRound",
    "PackBits", "UnpackBits",
}


MAX_UNIMPLEMENTED_NAMED_TRAPS = 175


def named_trap_ops():
    return ({0xA800 | op for op in traps.TB}
            | {0xA200 | op for op in traps.HFS}
            | {0xA000 | op for op in traps.OS})


class TrapCoverageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            cls.found_traps = survey.implemented_traps(g)
            cls.found_imports = survey.implemented_imports(g)

    def test_bit_and_longmul_traps_are_registered(self):
        for op, name in BIT_TRAPS.items():
            with self.subTest(op=f"{op:04X}", name=name):
                self.assertEqual(traps.trap_name(op), name)
                self.assertIn(survey.normalise(op), self.found_traps)

    def test_fixed_math_traps_are_registered(self):
        for op, name in MATH_TRAPS.items():
            with self.subTest(op=f"{op:04X}", name=name):
                self.assertEqual(traps.trap_name(op), name)
                self.assertIn(survey.normalise(op), self.found_traps)

    def test_packbits_traps_are_registered(self):
        for op, name in PACKING_TRAPS.items():
            with self.subTest(op=f"{op:04X}", name=name):
                self.assertEqual(traps.trap_name(op), name)
                self.assertIn(survey.normalise(op), self.found_traps)

    def test_utility_imports_are_registered(self):
        for name in sorted(UTILITY_IMPORTS):
            with self.subTest(name=name):
                self.assertIn(name, self.found_imports)

    def test_unimplemented_named_trap_count_is_ratcheted(self):
        missing = named_trap_ops() - self.found_traps
        self.assertLessEqual(len(missing), MAX_UNIMPLEMENTED_NAMED_TRAPS)


if __name__ == "__main__":
    unittest.main()
