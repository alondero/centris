"""Macintosh A-line trap names (OS traps A0xx-A0FF, Toolbox traps A800-ABFF)."""

OS = {
    0x00: "Open", 0x01: "Close", 0x02: "Read", 0x03: "Write", 0x04: "Control", 0x05: "Status",
    0x06: "KillIO", 0x07: "GetVolInfo", 0x08: "Create", 0x09: "Delete", 0x0A: "OpenRF",
    0x0B: "Rename", 0x0C: "GetFileInfo", 0x0D: "SetFileInfo", 0x0E: "UnmountVol",
    0x0F: "MountVol", 0x10: "Allocate", 0x11: "GetEOF", 0x12: "SetEOF", 0x13: "FlushVol",
    0x14: "GetVol", 0x15: "SetVol", 0x16: "InitQueue", 0x17: "Eject", 0x18: "GetFPos",
    0x19: "InitZone", 0x1A: "GetZone", 0x1B: "SetZone", 0x1C: "FreeMem", 0x1D: "MaxMem",
    0x1E: "NewPtr", 0x1F: "DisposePtr", 0x20: "SetPtrSize", 0x21: "GetPtrSize",
    0x22: "NewHandle", 0x23: "DisposeHandle", 0x24: "SetHandleSize", 0x25: "GetHandleSize",
    0x26: "HandleZone", 0x27: "ReallocHandle", 0x28: "RecoverHandle", 0x29: "HLock",
    0x2A: "HUnlock", 0x2B: "EmptyHandle", 0x2C: "InitApplZone", 0x2D: "SetApplLimit",
    0x2E: "BlockMove", 0x2F: "PostEvent", 0x30: "OSEventAvail", 0x31: "GetOSEvent",
    0x32: "FlushEvents", 0x33: "VInstall", 0x34: "VRemove", 0x35: "OffLine", 0x36: "MoreMasters",
    0x37: "ReadParam", 0x38: "WriteParam", 0x39: "ReadDateTime", 0x3A: "SetDateTime",
    0x3B: "Delay", 0x3C: "CmpString", 0x3D: "DrvrInstall", 0x3E: "DrvrRemove", 0x3F: "InitUtil",
    0x40: "ResrvMem", 0x41: "SetFilLock", 0x42: "RstFilLock", 0x43: "SetFilType", 0x44: "SetFPos",
    0x45: "FlushFile", 0x46: "GetTrapAddress", 0x47: "SetTrapAddress", 0x48: "PtrZone",
    0x49: "HPurge", 0x4A: "HNoPurge", 0x4B: "SetGrowZone", 0x4C: "CompactMem", 0x4D: "PurgeMem",
    0x4E: "AddDrive", 0x50: "RelString", 0x51: "ReadXPRam", 0x55: "StripAddress",
    0x60: "FSDispatch", 0x61: "MaxBlock", 0x62: "PurgeSpace", 0x63: "MaxApplZone", 0x64: "MoveHHi",
    0x65: "StackSpace", 0x66: "NewEmptyHandle", 0x67: "HSetRBit", 0x68: "HClrRBit",
    0x69: "HGetState", 0x6A: "HSetState", 0x90: "SysEnvirons", 0xAD: "Gestalt",
    0xBD: "CacheFlush",
}

TB = {
    0x000: "SoundDispatch", 0x001: "SndDisposeChannel", 0x002: "SndAddModifier",
    0x003: "SndDoCommand", 0x004: "SndDoImmediate", 0x005: "SndPlay", 0x006: "SndControl",
    0x007: "SndNewChannel", 0x01F: "Get1Resource", 0x026: "InsertMenuItem", 0x034: "SetFScaleDisable",
    0x03A: "ZoomWindow", 0x03B: "TrackBox", 0x050: "InitCursor", 0x051: "SetCursor",
    0x052: "HideCursor", 0x053: "ShowCursor", 0x060: "WaitNextEvent", 0x061: "Random",
    0x062: "ForeColor", 0x063: "BackColor", 0x065: "GetPixel", 0x06E: "InitGraf", 0x06F: "OpenPort",
    0x070: "LocalToGlobal", 0x071: "GlobalToLocal", 0x073: "SetPort", 0x074: "GetPort",
    0x078: "SetOrigin", 0x079: "SetClip", 0x07A: "GetClip", 0x07B: "ClipRect", 0x07C: "BackPat",
    0x07D: "ClosePort", 0x080: "SetPt", 0x081: "EqualPt", 0x082: "StdText", 0x083: "DrawChar",
    0x084: "DrawString", 0x085: "DrawText", 0x086: "TextWidth", 0x087: "TextFont",
    0x088: "TextFace", 0x089: "TextMode", 0x08A: "TextSize", 0x08B: "GetFontInfo",
    0x08C: "StringWidth", 0x08D: "CharWidth", 0x091: "LineTo", 0x092: "Line", 0x093: "MoveTo",
    0x094: "Move", 0x096: "HidePen", 0x097: "ShowPen", 0x098: "GetPenState", 0x099: "SetPenState",
    0x09A: "GetPen", 0x09B: "PenSize", 0x09C: "PenMode", 0x09D: "PenPat", 0x09E: "PenNormal",
    0x09F: "Unimplemented", 0x0A1: "FrameRect", 0x0A2: "PaintRect", 0x0A3: "EraseRect",
    0x0A4: "InvertRect", 0x0A5: "FillRect", 0x0A6: "EqualRect", 0x0A7: "SetRect",
    0x0A8: "OffsetRect", 0x0A9: "InsetRect", 0x0AA: "SectRect", 0x0AB: "UnionRect",
    0x0AD: "PtInRect", 0x0AE: "EmptyRect", 0x0B0: "FrameRoundRect", 0x0B1: "PaintRoundRect",
    0x0B7: "FrameOval", 0x0B8: "PaintOval", 0x0D8: "NewRgn", 0x0D9: "DisposeRgn", 0x0DC: "CopyRgn",
    0x0DD: "SetEmptyRgn", 0x0DE: "SetRectRgn", 0x0DF: "RectRgn", 0x0E0: "OffsetRgn",
    0x0E2: "EmptyRgn", 0x0E4: "SectRgn", 0x0E5: "UnionRgn", 0x0E6: "DiffRgn", 0x0E8: "PtInRgn",
    0x0EA: "SetStdProcs", 0x0EC: "CopyBits", 0x0EF: "ScrollRect", 0x0F5: "KillPicture",
    0x0F6: "DrawPicture", 0x0FD: "PrGlue", 0x0FE: "InitFonts", 0x0FF: "GetFontName",
    0x100: "GetFNum", 0x104: "DrawGrowIcon", 0x110: "GetWMgrPort", 0x112: "InitWindows",
    0x113: "NewWindow", 0x114: "DisposeWindow", 0x115: "ShowWindow", 0x116: "HideWindow",
    0x117: "GetWRefCon", 0x118: "SetWRefCon", 0x119: "GetWTitle", 0x11A: "SetWTitle",
    0x11B: "MoveWindow", 0x11C: "HiliteWindow", 0x11D: "SizeWindow", 0x11E: "TrackGoAway",
    0x11F: "SelectWindow", 0x120: "BringToFront", 0x121: "SendBehind", 0x122: "BeginUpdate",
    0x123: "EndUpdate", 0x124: "FrontWindow", 0x125: "DragWindow", 0x127: "InvalRgn",
    0x128: "InvalRect", 0x129: "ValidRgn", 0x12A: "ValidRect", 0x12B: "GrowWindow",
    0x12C: "FindWindow", 0x12D: "CloseWindow", 0x130: "InitMenus", 0x131: "NewMenu",
    0x132: "DisposeMenu", 0x133: "AppendMenu", 0x134: "ClearMenuBar", 0x135: "InsertMenu",
    0x136: "DeleteMenu", 0x137: "DrawMenuBar", 0x138: "HiliteMenu", 0x139: "EnableItem",
    0x13A: "DisableItem", 0x13D: "MenuSelect", 0x13E: "MenuKey", 0x144: "SetItemMark",
    0x145: "CheckItem", 0x146: "GetMenuItemText", 0x147: "SetMenuItemText", 0x149: "GetMenuHandle",
    0x14D: "AppendResMenu", 0x150: "CountMItems", 0x152: "DeleteMenuItem", 0x153: "UpdateControls",
    0x154: "NewControl", 0x155: "DisposeControl", 0x156: "KillControls", 0x157: "ShowControl",
    0x158: "HideControl", 0x159: "MoveControl", 0x15C: "SizeControl", 0x15D: "HiliteControl",
    0x160: "GetControlValue", 0x161: "GetControlMinimum", 0x162: "GetControlMaximum",
    0x163: "SetControlValue", 0x164: "SetControlMinimum", 0x165: "SetControlMaximum",
    0x166: "TestControl", 0x168: "TrackControl", 0x169: "DrawControls", 0x16C: "FindControl",
    0x16D: "Draw1Control", 0x170: "GetNextEvent", 0x171: "EventAvail", 0x172: "GetMouse",
    0x173: "StillDown", 0x174: "Button", 0x175: "TickCount", 0x176: "GetKeys",
    0x177: "WaitMouseUp", 0x17B: "InitDialogs", 0x17C: "GetNewDialog", 0x17D: "NewDialog",
    0x17E: "SelectDialogItemText", 0x17F: "IsDialogEvent", 0x180: "DialogSelect",
    0x181: "DrawDialog", 0x182: "CloseDialog", 0x183: "DisposeDialog", 0x185: "Alert",
    0x186: "StopAlert", 0x187: "NoteAlert", 0x188: "CautionAlert", 0x18B: "ParamText",
    0x18D: "GetDialogItem", 0x18E: "SetDialogItem", 0x18F: "SetDialogItemText",
    0x190: "GetDialogItemText", 0x191: "ModalDialog", 0x192: "DetachResource",
    0x194: "CurResFile", 0x195: "InitResources", 0x197: "OpenResFile", 0x198: "UseResFile",
    0x19A: "CloseResFile", 0x19B: "SetResLoad", 0x19C: "CountResources", 0x19D: "GetIndResource",
    0x1A0: "GetResource", 0x1A1: "GetNamedResource", 0x1A2: "LoadResource",
    0x1A3: "ReleaseResource", 0x1A5: "SizeResource", 0x1AF: "ResError", 0x1B2: "SystemEvent",
    0x1B3: "SystemClick", 0x1B4: "SystemTask", 0x1B6: "OpenDeskAcc", 0x1B9: "GetCursor",
    0x1BA: "GetString", 0x1BB: "GetIcon", 0x1BC: "GetPicture", 0x1BD: "GetNewWindow",
    0x1BE: "GetNewControl", 0x1BF: "GetMenu", 0x1C0: "GetNewMBar", 0x1C2: "SystemEdit",
    0x1C6: "SecondsToDate", 0x1C8: "SysBeep", 0x1C9: "SysError", 0x1CB: "TEGetText",
    0x1CC: "TEInit", 0x1CD: "TEDispose", 0x1CE: "TETextBox", 0x1CF: "TESetText",
    0x1D0: "TECalText", 0x1D1: "TESetSelect", 0x1D2: "TENew", 0x1D3: "TEUpdate",
    0x1D4: "TEClick", 0x1D5: "TECopy", 0x1D6: "TECut", 0x1D7: "TEDelete", 0x1D8: "TEActivate",
    0x1D9: "TEDeactivate", 0x1DA: "TEIdle", 0x1DB: "TEPaste", 0x1DC: "TEKey", 0x1DD: "TEScroll",
    0x1DE: "TEInsert", 0x1E0: "Munger", 0x1E1: "HandToHand", 0x1E2: "PtrToXHand",
    0x1E3: "PtrToHand", 0x1E4: "HandAndHand", 0x1E7: "Pack0", 0x1E8: "Pack1", 0x1E9: "Pack2",
    0x1EA: "Pack3", 0x1EB: "Pack4", 0x1EC: "Pack5", 0x1ED: "Pack6", 0x1EE: "Pack7",
    0x1F0: "LoadSeg", 0x1F1: "UnloadSeg", 0x1F4: "ExitToShell", 0x1F5: "GetAppParms",
    0x1FC: "ZeroScrap", 0x1FD: "GetScrap", 0x1FE: "PutScrap", 0x1FF: "Debugger",
    0x200: "OpenCPort", 0x207: "NewPixPat", 0x208: "DisposePixPat", 0x20A: "PenPixPat",
    0x20B: "BackPixPat", 0x20C: "GetPixPat", 0x214: "RGBForeColor", 0x215: "RGBBackColor",
    0x219: "GetForeColor", 0x21A: "GetBackColor", 0x21E: "GetCIcon", 0x21F: "PlotCIcon",
    0x225: "DisposeCIcon", 0x227: "GetMaxDevice", 0x229: "GetDeviceList", 0x22A: "GetMainDevice",
    0x231: "SetGDevice", 0x232: "GetGDevice", 0x245: "NewCWindow", 0x246: "GetNewCWindow",
    0x252: "HighLevelFSDispatch", 0x31D: "QDExtensions", 0x3FF: "DebugStr",
}


def trap_name(op):
    if op & 0x0800:
        return TB.get(op & 0x3FF, f"Toolbox_{op & 0x3FF:03X}")
    return OS.get(op & 0xFF, f"OS_{op & 0xFF:02X}")


def c_table():
    lines = ["/* generated by recomp/traps.py */", "#include <stddef.h>",
             "const char *trap_name(unsigned op) {",
             "    if (op & 0x0800) switch (op & 0x3FF) {"]
    for k, v in sorted(TB.items()):
        lines.append(f"        case 0x{k:03X}: return \"{v}\";")
    lines.append("        default: return \"Toolbox?\";\n    }")
    lines.append("    switch (op & 0xFF) {")
    for k, v in sorted(OS.items()):
        lines.append(f"        case 0x{k:02X}: return \"{v}\";")
    lines.append("        default: return \"OS?\";\n    }\n}")
    return "\n".join(lines) + "\n"
