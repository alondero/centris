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
        Pack14 RestoreEntries RmveReference RsrcMapEntry SaveEntries SetClientID SetCtlColor
        SetDeskCPat SetMCEntries SetMCInfo SetWinColor Translate24To32
    """,
}

IMPORTS_STANDING_FOR_A_TRAP = {
    "AliasDispatch": ("FindFolder", "NewAlias", "NewAliasMinimal", "ResolveAlias", "ResolveAliasFile", "MatchAlias",
                      "UpdateAlias", "GetAliasInfo", "FollowFinderAlias", "IsAliasFile"),
    "Close": ("PBCloseSync", "PBCloseAsync"),
    "CmpString": ("EqualString",),
    "Delete": ("PBDeleteSync", "PBDeleteAsync"),
    "Chain": ("LaunchApplication",),
    "DialogDispatch": ("SetDialogDefaultItem", "SetDialogCancelItem", "StdFilterProc"),
    "FlushFile": ("PBFlushFileSync", "PBFlushFileAsync"),
    "FontDispatch": ("IsOutline", "OutlineMetrics", "SetOutlinePreferred", "GetOutlinePreferred",
                     "SetPreserveGlyph", "GetPreserveGlyph", "FlushFonts"),
    "FSDispatch": ("PBOpenDFSync", "PBOpenDFAsync"),
    "GetFileInfo": ("PBGetFInfoSync", "PBGetFInfoAsync"),
    "GetVolInfo": ("PBGetVInfoSync", "PBGetVInfoAsync"),
    "HFSDispatch": ("PBGetCatInfoSync", "PBSetCatInfoSync", "PBGetFCBInfoSync", "PBOpenWDSync", "PBCloseWDSync",
                    "PBGetWDInfoSync", "PBDirCreateSync", "PBCatMoveSync", "PBCatSearchSync", "PBHOpenDFSync",
                    "PBMakeFSSpecSync", "PBHGetVolParmsSync"),
    "HGetFileInfo": ("PBHGetFInfoSync", "PBHGetFInfoAsync"),
    "HGetVInfo": ("PBHGetVInfoSync", "PBHGetVInfoAsync"),
    "HighLevelFSDispatch": ("FSMakeFSSpec", "FSpOpenDF", "FSpOpenRF", "FSpCreate", "FSpDelete", "FSpExchangeFiles"),
    "HSetFileInfo": ("PBHSetFInfoSync", "PBHSetFInfoAsync"),
    "HUnmountVol": ("PBUnmountVol",),
    "Launch": ("LaunchApplication",),
    "LwrString": ("LowercaseText", "StripDiacritics", "UppercaseStripDiacritics"),
    "MountVol": ("PBMountVol",),
    "OffLine": ("PBOffLine",),
    "OSDispatch": ("TempNewHandle", "TempDisposeHandle", "TempFreeMem", "TempMaxMem", "TempHLock", "TempHUnlock",
                   "GetCurrentProcess", "GetNextProcess", "GetFrontProcess", "GetProcessInformation",
                   "SetFrontProcess", "WakeUpProcess", "SameProcess"),
    "Pack0": ("LActivate", "LAddColumn", "LAddRow", "LAddToCell", "LAutoScroll", "LCellSize", "LClick", "LClrCell",
              "LDelColumn", "LDelRow", "LDispose", "LDraw", "LGetCell", "LGetCellDataLocation", "LGetSelect",
              "LLastClick", "LNew", "LNextCell", "LRect", "LScroll", "LSearch", "LSetCell", "LSetDrawingMode",
              "LSetSelect", "LSize", "LUpdate"),
    "Pack12": ("CMY2RGB", "GetColor", "HSL2RGB", "HSV2RGB", "RGB2CMY", "RGB2HSL", "RGB2HSV"),
    "Pack15": ("GetPictInfo", "GetPixMapInfo", "NewPictInfo", "RecordPictInfo", "RecordPixMapInfo",
               "RetrievePictInfo", "DisposePictInfo"),
    "Pack2": ("DIBadMount", "DIFormat", "DILoad", "DIUnload", "DIVerify", "DIZero"),
    "Pack3": ("SFGetFile", "SFPutFile", "SFPGetFile", "SFPPutFile", "StandardGetFile", "StandardPutFile"),
    "Pack6": ("DateString", "TimeString", "LongDateString", "LongTimeString", "GetIntlResource"),
    "Pack7": ("NumToString", "StringToNum"),
    "PaletteDispatch": ("GetGray", "HasDepth", "SetDepth", "SaveFore", "SaveBack", "RestoreFore", "RestoreBack"),
    "PrGlue": ("PrOpen", "PrClose", "PrOpenDoc", "PrCloseDoc", "PrOpenPage", "PrClosePage", "PrValidate"),
    "QDExtensions": ("NewGWorld", "UpdateGWorld", "DisposeGWorld", "GetGWorld", "SetGWorld", "LockPixels"),
    "Read": ("PBReadSync", "PBReadAsync", "FSRead"),
    "ResourceDispatch": ("ReadPartialResource", "WritePartialResource", "SetResourceSize"),
    "RstFilLock": ("PBRstFLockSync", "RstFLock"),
    "ScriptUtil": ("FontScript", "FontToScript", "IntlScript", "KeyScript", "GetScriptVariable",
                   "GetScriptManagerVariable", "SetScriptManagerVariable", "StyledLineBreak", "VisibleLength"),
    "SetFileInfo": ("PBSetFInfoSync", "PBSetFInfoAsync"),
    "SetFilLock": ("PBSetFLockSync", "SetFLock"),
    "SetFilType": ("PBSetFVersSync", "PBSetFVersAsync"),
    "ShutDown": ("ShutDwnPower", "ShutDwnStart"),
    "SoundDispatch": ("SndChannelStatus", "SndManagerStatus", "SndPlayDoubleBuffer", "SndSoundManagerVersion"),
    "TEDispatch": ("TESetStyle", "TEGetStyle", "TEStyleInsert", "TEGetPoint", "TEGetHeight", "TEContinuousStyle"),
    "UprString": ("UpperString",),
    "Write": ("PBWriteSync", "PBWriteAsync", "FSWrite"),
}

NOT_CALLED_FROM_POWERPC = {
    "ADBOp": "the Apple Desktop Bus has no devices to talk to",
    "ADBReInit": "the Apple Desktop Bus has no devices to talk to",
    "CountADBs": "the Apple Desktop Bus has no devices to talk to",
    "GetADBInfo": "the Apple Desktop Bus has no devices to talk to",
    "GetIndADB": "the Apple Desktop Bus has no devices to talk to",
    "SetADBInfo": "the Apple Desktop Bus has no devices to talk to",
    "AttachVBL": "there are no slots",
    "SlotManager": "there are no slots",
    "SlotVInstall": "there are no slots",
    "SlotVRemove": "there are no slots",
    "PowerOff": "PowerPC code calls ShutDwnPower",
    "DrvrInstall": "installs a 68k driver",
    "DrvrRemove": "removes a 68k driver",
    "HWPriv": "PowerPC code calls FlushInstructionCache and its relatives",
    "LoadSeg": "the 68k jump table's segment loader",
    "Pack1": "reserved package without a selector",
    "Pack4": "68k SANE; PowerPC code imports MathLib",
    "Pack5": "68k SANE; PowerPC code imports MathLib",
    "PMgrOp": "register interface of the 68k Power Manager",
    "ReadParam": "called by the 68k start-up code only",
    "ReadXPRam": "register interface to the clock chip",
    "SetTrapAddress": "patches the 68k trap table",
    "Unimplemented": "the marker for an absent trap",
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

    def implemented_trap_names(self):
        return {traps.trap_name(op) for op in named_trap_ops() if op in self.found_traps}

    def test_every_implemented_trap_has_a_powerpc_import_or_a_reason(self):
        covered = self.found_imports | IMPORTS_STANDING_FOR_A_TRAP.keys() | NOT_CALLED_FROM_POWERPC.keys()
        self.assertEqual(sorted(self.implemented_trap_names() - covered), [])

    def test_imports_standing_for_a_trap_exist(self):
        for trap, names in IMPORTS_STANDING_FOR_A_TRAP.items():
            with self.subTest(trap=trap):
                self.assertEqual(sorted(set(names) - self.found_imports), [])

    def test_import_exceptions_are_still_needed(self):
        exceptions = IMPORTS_STANDING_FOR_A_TRAP.keys() | NOT_CALLED_FROM_POWERPC.keys()
        self.assertEqual(sorted(exceptions - self.implemented_trap_names()), [])
        self.assertEqual(sorted(exceptions & self.found_imports), [])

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
