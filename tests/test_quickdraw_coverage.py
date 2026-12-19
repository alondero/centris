"""Completeness audit of QuickDraw / Color QuickDraw runtime coverage (issue #17).

Every routine in Apple's QuickDraw reference is checked for a 68k trap (or a
selector of a dispatcher trap) and for a matching PowerPC import, so a gap shows
up here rather than as an unimplemented call when a program runs. The survey
helpers are checked too, so a missing call is reported by routine name.
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import config, survey, traps  # noqa: E402
from tests.test_library import game_dir  # noqa: E402

# Routine names listed in Apple's QuickDraw and Color QuickDraw reference (237).
APPLE_QUICKDRAW_ROUTINES = [
    "AddPt", "AllocCursor", "AllowPurgePixels", "BackColor",
    "BackPat", "BackPixPat", "BitMapToRegion", "CTabChanged",
    "CalcCMask", "CalcMask", "ClipRect", "CloseCPort",
    "ClosePicture", "ClosePoly", "ClosePort", "CloseRgn",
    "ColorBit", "CopyBits", "CopyDeepMask", "CopyMask",
    "CopyPixMap", "CopyPixPat", "CopyRgn", "DeltaPoint",
    "DeviceLoop", "DiffRgn", "DisposeCCursor", "DisposeCTable",
    "DisposeGDevice", "DisposeGWorld", "DisposePictInfo", "DisposePixMap",
    "DisposePixPat", "DisposeRgn", "DisposeScreenBuffer", "DrawPicture",
    "EmptyRect", "EmptyRgn", "EqualPt", "EqualRect",
    "EqualRgn", "EraseArc", "EraseOval", "ErasePoly",
    "EraseRect", "EraseRgn", "EraseRoundRect", "FillArc",
    "FillCArc", "FillCOval", "FillCPoly", "FillCRect",
    "FillCRgn", "FillCRoundRect", "FillOval", "FillPoly",
    "FillRect", "FillRgn", "FillRoundRect", "ForeColor",
    "FrameArc", "FrameOval", "FramePoly", "FrameRect",
    "FrameRgn", "FrameRoundRect", "GDeviceChanged", "GetBackColor",
    "GetCCursor", "GetCPixel", "GetCTable", "GetClip",
    "GetCursor", "GetDeviceList", "GetForeColor", "GetGDevice",
    "GetGWorld", "GetGWorldDevice", "GetGWorldPixMap", "GetGray",
    "GetIndPattern", "GetMainDevice", "GetMaxDevice", "GetNextDevice",
    "GetPattern", "GetPen", "GetPenState", "GetPictInfo",
    "GetPicture", "GetPixBaseAddr", "GetPixMapInfo", "GetPixPat",
    "GetPixel", "GetPixelsState", "GetPort", "GlobalToLocal",
    "HasDepth", "HideCursor", "HidePen", "Hide_Cursor",
    "HiliteColor", "InitCPort", "InitCursor", "InitCursorCtl",
    "InitGDevice", "InitGraf", "InitPort", "InsetRect",
    "InsetRgn", "InvertArc", "InvertOval", "InvertPoly",
    "InvertRect", "InvertRgn", "InvertRoundRect", "KillPicture",
    "KillPoly", "Line", "LineTo", "LocalToGlobal",
    "LockPixels", "MakeRGBPat", "MapPoly", "MapPt",
    "MapRect", "MapRgn", "Move", "MovePortTo",
    "MoveTo", "MyCalcColorTable", "MyColorSearch", "MyDisposeColorPickMethod",
    "MyDrawingProc", "MyInitPickMethod", "MyRecordColors", "NewGDevice",
    "NewGWorld", "NewPictInfo", "NewPixMap", "NewPixPat",
    "NewRgn", "NewScreenBuffer", "NewTempScreenBuffer", "NoPurgePixels",
    "ObscureCursor", "OffsetPoly", "OffsetRect", "OffsetRgn",
    "OpColor", "OpenCPicture", "OpenCPort", "OpenPicture",
    "OpenPoly", "OpenPort", "OpenRgn", "PaintArc",
    "PaintOval", "PaintPoly", "PaintRect", "PaintRgn",
    "PaintRoundRect", "PenMode", "PenNormal", "PenPat",
    "PenPixPat", "PenSize", "PicComment", "PixMap32Bit",
    "PixPatChanged", "PortChanged", "PortSize", "Pt2Rect",
    "PtInRect", "PtInRgn", "PtToAngle", "QDDone",
    "QDError", "RGBBackColor", "RGBForeColor", "RecordPictInfo",
    "RecordPixMapInfo", "RectInRgn", "RectRgn", "RetrievePictInfo",
    "RotateCursor", "ScalePt", "ScreenRes", "ScrollRect",
    "SectRect", "SectRgn", "SeedCFill", "SeedFill",
    "SetCCursor", "SetCPixel", "SetClip", "SetCursor",
    "SetDepth", "SetDeviceAttribute", "SetEmptyRgn", "SetGDevice",
    "SetGWorld", "SetOrigin", "SetPenState", "SetPixelsState",
    "SetPort", "SetPortBits", "SetPortPix", "SetPt",
    "SetRect", "SetRectRgn", "SetStdCProcs", "SetStdProcs",
    "ShieldCursor", "ShowCursor", "ShowPen", "Show_Cursor",
    "SpinCursor", "StdArc", "StdBits", "StdComment",
    "StdGetPic", "StdLine", "StdOval", "StdPoly",
    "StdPutPic", "StdRRect", "StdRect", "StdRgn",
    "StdText", "StdTxtMeas", "SubPt", "TestDeviceAttribute",
    "UnionRect", "UnionRgn", "UnlockPixels", "UpdateGWorld",
    "XorRgn",
]

# Spellings used by Apple's reference that differ from the trap and import tables.
TRAP_ALIASES = {
    "BitMapToRegion": "BitMapRgn",
    "DisposeCCursor": "DisposCCursor",
    "Hide_Cursor": "HideCursor",
    "SetPortBits": "SetPBits",
    "Show_Cursor": "ShowCursor",
    "StdTxtMeas": "StdTxMeas",
}
IMPORT_ALIASES = {
    "Hide_Cursor": "HideCursor",
    "Show_Cursor": "ShowCursor",
    "StdTxtMeas": "StdTxMeas",
}

# Routines in the reference that are not Toolbox traps: application callback
# routines (the My* methods) and Cursor Utilities helpers that live in a library
# rather than a QuickDraw trap.
NON_TRAP = {
    "InitCursorCtl", "MyCalcColorTable", "MyColorSearch", "MyDisposeColorPickMethod",
    "MyDrawingProc", "MyInitPickMethod", "MyRecordColors", "RotateCursor", "ScreenRes",
    "SpinCursor",
}

# GetIndPattern is supplied as a PowerPC import only; the 68k trap is the one
# documented exception to the 68k trap table.
PPC_ONLY = {"GetIndPattern"}


class QuickDrawCoverageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as tmp:
            g = config.load(game_dir(tmp))
            cls.found_traps = survey.implemented_traps(g)
            cls.found_imports = survey.implemented_imports(g)
        cls.tb_by_name = {v: 0xA800 | k for k, v in traps.TB.items()}
        cls.os_by_name = {v: 0xA000 | k for k, v in traps.OS.items()}
        cls.selector_traps = {}
        for trap, names in traps.SELECTORS.items():
            for name in names.values():
                cls.selector_traps.setdefault(name, set()).add(trap)

    def _trap_registered(self, name):
        op = self.tb_by_name.get(name)
        if op is None:
            op = self.os_by_name.get(name)
        if op is not None and survey.normalise(op) in self.found_traps:
            return True
        parents = self.selector_traps.get(name)
        return bool(parents) and all(survey.normalise(t) in self.found_traps for t in parents)

    def test_reference_routine_list(self):
        self.assertEqual(len(APPLE_QUICKDRAW_ROUTINES), 237)
        self.assertEqual(len(set(APPLE_QUICKDRAW_ROUTINES)), 237)

    def test_every_routine_has_68k_handler_and_ppc_import(self):
        missing_68k = []
        missing_ppc = []
        for listed in APPLE_QUICKDRAW_ROUTINES:
            if listed in NON_TRAP:
                continue
            trap_name = TRAP_ALIASES.get(listed, listed)
            import_name = IMPORT_ALIASES.get(listed, listed)
            if listed not in PPC_ONLY and not self._trap_registered(trap_name):
                missing_68k.append(listed)
            if import_name not in self.found_imports:
                missing_ppc.append(listed)
        self.assertEqual(missing_68k, [], f"QuickDraw routines without a 68k trap: {missing_68k}")
        self.assertEqual(missing_ppc, [], f"QuickDraw routines without a PowerPC import: {missing_ppc}")
        self.assertIn("GetIndPattern", self.found_imports)

    def test_aliases_map_to_registered_traps(self):
        for listed, name in TRAP_ALIASES.items():
            self.assertIn(listed, APPLE_QUICKDRAW_ROUTINES)
            op = self.tb_by_name[name]
            self.assertIn(survey.normalise(op), self.found_traps, name)
            self.assertEqual(traps.trap_name(op), name)
        for listed, name in IMPORT_ALIASES.items():
            self.assertIn(listed, APPLE_QUICKDRAW_ROUTINES)
            self.assertIn(name, self.found_imports, name)
        self.assertEqual(TRAP_ALIASES["Hide_Cursor"], "HideCursor")
        self.assertEqual(TRAP_ALIASES["Show_Cursor"], "ShowCursor")
        self.assertEqual(TRAP_ALIASES["StdTxtMeas"], "StdTxMeas")

    def test_key_traps_and_imports_are_registered(self):
        for op, name in ((0xA817, "CopyMask"), (0xAB1D, "QDExtensions"), (0xAAA2, "PaletteDispatch"),
                         (0xA831, "Pack15"), (0xA836, "GetMaskTable"), (0xA838, "CalcMask"),
                         (0xA839, "SeedFill"), (0xA8B4, "FillRoundRect"), (0xA8B6, "StdOval"),
                         (0xA8C5, "StdPoly"), (0xA8D1, "StdRgn"), (0xA8EB, "StdBits"),
                         (0xA8ED, "StdTxMeas"), (0xAA0E, "FillCRect"), (0xAA07, "NewPixPat"),
                         (0xAA0D, "MakeRGBPat"), (0xAA21, "OpColor"), (0xAA22, "HiliteColor"),
                         (0xAA4F, "CalcCMask"), (0xAA50, "SeedCFill"), (0xAA51, "CopyDeepMask")):
            self.assertEqual(traps.trap_name(op), name)
            self.assertIn(survey.normalise(op), self.found_traps, name)
        for name in ("NewGWorld", "UpdateGWorld", "DisposeGWorld", "GetGWorld", "SetGWorld",
                     "GetGWorldDevice", "GetGWorldPixMap", "GetPixBaseAddr", "LockPixels",
                     "UnlockPixels", "AllowPurgePixels", "GetPixelsState", "PixMap32Bit",
                     "NewScreenBuffer", "DisposeScreenBuffer", "CopyMask", "CopyDeepMask",
                     "SeedCFill", "CalcCMask", "FillCRect", "FillCPoly", "FillCRgn",
                     "FillCOval", "FillCRoundRect", "NewPixPat", "MakeRGBPat", "CopyPixPat",
                     "PenPixPat", "BackPixPat", "OpColor", "HiliteColor", "OpenCPicture",
                     "ClosePicture", "StdRect", "StdBits", "StdTxMeas", "GetMaskTable",
                     "GetPictInfo", "GetPixMapInfo", "NewPictInfo", "RecordPictInfo",
                     "RecordPixMapInfo", "RetrievePictInfo", "DisposePictInfo"):
            self.assertIn(name, self.found_imports, name)

    def test_selector_names_and_formatting(self):
        self.assertEqual(survey.selector_name(0xAB1D, 0x00), "NewGWorld")
        self.assertEqual(survey.selector_name(0xAB1D, 0x03), "UpdateGWorld")
        self.assertEqual(survey.selector_name(0xAB1D, 0x17), "GetGWorldPixMap")
        self.assertIsNone(survey.selector_name(0xAB1D, 0x3A))
        self.assertEqual(survey.selector_name(0xAAA2, 0x0013), "SetDepth")
        self.assertEqual(survey.selector_name(0xAAA2, 0x0A13), "SetDepth")
        self.assertEqual(survey.selector_name(0xAAA2, 0x0014), "HasDepth")
        self.assertEqual(survey.selector_name(0xAAA2, 0x0C19), "GetGray")
        self.assertEqual(survey.selector_name(0xAAA2, 0x000A0C19), "GetGray")
        self.assertEqual(survey.selector_name(0xA831, 0x0800), "GetPictInfo")
        self.assertEqual(survey.selector_name(0xA831, 0x0801), "GetPixMapInfo")
        self.assertEqual(survey.selector_name(0xA831, 0x0602), "NewPictInfo")
        self.assertEqual(survey.selector_name(0xA831, 0x0403), "RecordPictInfo")
        self.assertEqual(survey.selector_name(0xA831, 0x0404), "RecordPixMapInfo")
        self.assertEqual(survey.selector_name(0xA831, 0x0505), "RetrievePictInfo")
        self.assertEqual(survey.selector_name(0xA831, 0x0206), "DisposePictInfo")
        self.assertIsNone(survey.selector_name(None, 1))
        self.assertIsNone(survey.selector_name(0x0000, 1))
        self.assertIsNone(survey.selector_name(0xA831, 0xFFFF))
        self.assertEqual(survey.format_selector(0xAB1D, 0x03), "3(UpdateGWorld)")
        self.assertEqual(survey.format_selector(0xAB1D, None), "?")
        self.assertEqual(survey.format_selector(0xAB1D, 0xFF), "0xff")

    def test_survey_report_names_missing_selector_calls(self):
        used = {0xAB1D: {0x03}, 0xAAA2: {0x0C19}, 0xA831: {0x0801}}
        missing = sorted(used)
        details = ("m68k", used, missing, None)
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(survey, "analyse_details", return_value=details):
            g = config.load(game_dir(tmp))
            with contextlib.redirect_stdout(out):
                rc = survey.report(g)
        text = out.getvalue()
        self.assertEqual(rc, 1)
        self.assertIn("MISSING AB1D QDExtensions", text)
        self.assertIn("3(UpdateGWorld)", text)
        self.assertIn("C19(GetGray)", text)
        self.assertIn("801(GetPixMapInfo)", text)


if __name__ == "__main__":
    unittest.main()
