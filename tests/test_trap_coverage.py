"""Coverage audit for the Toolbox, HFS and OS trap table (issue #67)."""
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import config, survey, traps
from tests.test_library import game_dir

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


TRAPS_WITHOUT_A_HANDLER = {
    "optional system software that Gestalt does not report": """
        ALMDispatch AVLTreeDispatch AppearanceDispatch CodecDispatch CollectionMgr CommToolboxDispatch
        ComponentDispatch ControlStripDispatch CursorDeviceDispatch DictionaryDispatch DigitalSignature
        DisplayDispatch DockingDispatch DragDispatch ExpansionManager FileMappingDispatch NQDMisc OCEUtils PPC
        Pack11 Pack13 Pack8 Pack9 QDExtensions2 QuickTime SpeechRecognitionDispatch TBDispatch
        TextServicesDispatch ThreadDispatch TranslationDispatch
    """,
    "hardware, drivers and start-up settings": """
        DoVBLTask EgretDispatch GetDefaultStartup GetOSDefault GetVideoDefault IOPInfoAccess IOPMoveData
        IOPMsgRequest InternalWait PowerDispatch PowerMgrDispatch RDrvrInstall SCSIAtomic SCSIDispatch
        SIntInstall SIntRemove ServerDispatch SetDefaultStartup SetOSDefault SetVideoDefault Sleep VADBProc
        WriteXPRam
    """,
    "parts of the system that only the system calls": """
        ClipAbove DebugUtil DrawNew FMSwapFont FSMDispatch HFSUtilDispatch HeapDispatch InitEvents InitFS
        InitProcMenu Layout MethodDispatch ModalDialogMenuSetup PutIcon RsrcZoneInit SaveOld SetApplBase
        StdOpcodeProc SysDebugDispatch TEFindLine TEFindWord XMunger
    """,
    "mixed 68k and PowerPC code, which is recompiled as one or the other": """
        CodeFragmentDispatch MixedModeDispatch
    """,
    "reached through the handler of the call without the HFS bit": """
        AllocContig
    """,
    "still to be written": """
        AddComp AddReference ControlDispatch DTInstall DeferUserFn DelComp DelMCEntries DispMCInfo DragTheRgn
        GestaltValueDispatch GetAuxCtl GetMCEntry GetMCInfo IconDispatch MemoryDispatch MenuDispatch Pack10
        Pack12 Pack14 ProtectEntry RestoreEntries RmveReference RsrcMapEntry SaveEntries SetClientID SetCtlColor
        SetDeskCPat SetMCEntries SetMCInfo SetWinColor Translate24To32
    """,
}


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

    def test_every_named_trap_has_a_handler_or_a_reason(self):
        documented = {name for names in TRAPS_WITHOUT_A_HANDLER.values() for name in names.split()}
        missing = {traps.trap_name(op) for op in named_trap_ops() - self.found_traps}
        self.assertEqual(missing - documented, set())

    def test_reasons_name_each_known_trap_once(self):
        documented = [name for names in TRAPS_WITHOUT_A_HANDLER.values() for name in names.split()]
        known = {traps.trap_name(op) for op in named_trap_ops()}
        self.assertEqual(sorted(set(documented)), sorted(documented))
        self.assertEqual(set(documented) - known, set())


if __name__ == "__main__":
    unittest.main()
