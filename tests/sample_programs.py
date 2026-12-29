"""Two tiny original Macintosh programs, one 68k and one PowerPC, assembled here so that tests can
take a whole program through the build without anyone's copy of a real one.

Both do the same thing: open a window, paint a rectangle, frame five squares at computed positions,
then invert the rectangle on each mouse click and quit on a key.

`python -m tests.sample_programs FOLDER` writes both as disk images, for `centris new --source`.
"""
import os
import struct
import sys
from collections import namedtuple

import machfs

from centris import traps
from tests.test_library import resource_fork

Rect = namedtuple("Rect", "left top right bottom")
SCREEN = (640, 480)
WINDOW = Rect(20, 50, 400, 300)
PAINTED = Rect(250, 150, 300, 200)
SQUARES = [(x, (200 - x) >> 1, x + 30, ((200 - x) >> 1) + 30) for x in range(20, 220, 40)]
MOUSE_DOWN, KEY_DOWN = 1, 3
TOOLBOX_TRAP = 0xA800
DESKTOP, WHITE, BLACK = (128, 128, 128), (255, 255, 255), (0, 0, 0)


def expected_rgb(inverted=False):
    """The screen as rows of RGB bytes, worked out from the drawing calls and not from a screenshot.
    WINDOW is in screen coordinates; everything drawn in it is relative to its corner."""
    width, height = SCREEN
    pixels = [[DESKTOP] * width for _ in range(height)]

    def fill(rect, colour, dx=WINDOW[0], dy=WINDOW[1]):
        left, top, right, bottom = rect
        for y in range(top + dy, bottom + dy):
            pixels[y][left + dx:right + dx] = [colour] * (right - left)

    fill(WINDOW, WHITE, 0, 0)
    for left, top, right, bottom in SQUARES:
        fill((left, top, right, bottom), BLACK)
        fill((left + 1, top + 1, right - 1, bottom - 1), WHITE)
    fill(PAINTED, WHITE if inverted else BLACK)
    return b"".join(bytes(c) for row in pixels for c in row)


def _rect(r):
    left, top, right, bottom = r
    return struct.pack(">4h", top, left, bottom, right)


TITLE = b"\x06Sample\0"


def _disk_image(data, rsrc):
    volume = machfs.Volume()
    volume.name = "Samples"
    app = machfs.File()
    app.type, app.creator, app.data, app.rsrc = b"APPL", b"SMPL", data, rsrc
    volume["Sample"] = app
    return volume.write(800 * 1024)


class _Code:
    """Machine code with labels: `ref` leaves a gap that `finish` fills from the label's distance.

    `listing` holds the assembly text of each 68k instruction, which a test compares with a disassembler."""

    def __init__(self):
        self.out, self.labels, self.refs, self.listing = bytearray(), {}, [], []

    def words(self, *values):
        self.out += b"".join(struct.pack(">H", v & 0xFFFF) for v in values)

    def longs(self, *values):
        self.out += b"".join(struct.pack(">I", v & 0xFFFFFFFF) for v in values)

    def asm(self, text, *words):
        self.listing.append((len(self.out), text))
        self.words(*words)

    def asm_to(self, label, text, opcode):
        """An instruction whose second word is the distance from that word to the label."""
        self.listing.append((len(self.out), text))
        self.words(opcode)
        self.ref(label, lambda out, at, distance: struct.pack_into(">h", out, at, distance))
        self.words(0)

    def trap(self, name):
        self.words(TOOLBOX_TRAP | next(number for number, known in traps.TB.items() if known == name))

    def label(self, name, data=b""):
        self.labels[name] = len(self.out)
        self.out += data

    def ref(self, label, patch):
        self.refs.append((len(self.out), label, patch))

    def finish(self):
        for at, label, patch in self.refs:
            patch(self.out, at, self.labels[label] - at)
        return bytes(self.out)


def m68k_code():
    c = _Code()
    c.asm("pea.l -$4(a5)", 0x486D, -4)
    c.trap("InitGraf")
    c.trap("InitFonts")
    c.trap("InitWindows")
    c.asm("clr.l -(a7)", 0x42A7)
    c.asm("clr.l -(a7)", 0x42A7)
    c.asm_to("window", "pea.l {window}(pc)", 0x487A)
    c.asm_to("title", "pea.l {title}(pc)", 0x487A)
    c.asm("move.w #$100, -(a7)", 0x3F3C, 0x0100)
    c.asm("clr.w -(a7)", 0x4267)
    c.asm("pea.l $ffff.w", 0x4878, 0xFFFF)
    c.asm("move.w #$100, -(a7)", 0x3F3C, 0x0100)
    c.asm("clr.l -(a7)", 0x42A7)
    c.trap("NewWindow")
    c.trap("SetPort")
    c.asm_to("painted", "pea.l {painted}(pc)", 0x487A)
    c.trap("PaintRect")
    c.asm("moveq #$4, d7", 0x7E04)
    c.label("square")
    c.asm("move.w d7, d0", 0x3007)
    c.asm("mulu.w #$28, d0", 0xC0FC, 40)
    c.asm("addi.w #$14, d0", 0x0640, 20)
    c.asm("move.w #$c8, d1", 0x323C, 200)
    c.asm("sub.w d0, d1", 0x9240)
    c.asm("asr.w #$1, d1", 0xE241)
    c.asm("pea.l -$100(a5)", 0x486D, -0x100)
    c.asm("move.w d0, -(a7)", 0x3F00)
    c.asm("move.w d1, -(a7)", 0x3F01)
    c.asm("addi.w #$1e, d0", 0x0640, 30)
    c.asm("move.w d0, -(a7)", 0x3F00)
    c.asm("addi.w #$1e, d1", 0x0641, 30)
    c.asm("move.w d1, -(a7)", 0x3F01)
    c.trap("SetRect")
    c.asm("pea.l -$100(a5)", 0x486D, -0x100)
    c.trap("FrameRect")
    c.asm_to("square", "dbra d7, {square}", 0x51CF)
    c.label("event")
    c.asm("clr.w -(a7)", 0x4267)
    c.asm("move.w #$ffff, -(a7)", 0x3F3C, 0xFFFF)
    c.asm("pea.l -$200(a5)", 0x486D, -0x200)
    c.trap("GetNextEvent")
    c.asm("tst.w (a7)+", 0x4A5F)
    c.asm("cmpi.w #$1, -$200(a5)", 0x0C6D, MOUSE_DOWN, -0x200)
    c.asm_to("not_mouse", "bne.w {not_mouse}", 0x6600)
    c.asm_to("painted", "pea.l {painted}(pc)", 0x487A)
    c.trap("InvertRect")
    c.asm_to("event", "bra.w {event}", 0x6000)
    c.label("not_mouse")
    c.asm("cmpi.w #$3, -$200(a5)", 0x0C6D, KEY_DOWN, -0x200)
    c.asm_to("event", "bne.w {event}", 0x6600)
    c.trap("ExitToShell")
    c.label("window", _rect(WINDOW))
    c.label("painted", _rect(PAINTED))
    c.label("title", TITLE)
    c.finish()
    return c


def m68k_program():
    code = bytes(m68k_code().out)
    jump_table = struct.pack(">4H", 0, 0x3F3C, 1, 0xA9F0)
    code0 = struct.pack(">4I", 0x20 + len(jump_table), 0x400, len(jump_table), 0x20) + jump_table
    return _disk_image(b"", resource_fork([(b"CODE", 0, code0), (b"CODE", 1, struct.pack(">HH", 0, 1) + code)]))


class _PpcCode(_Code):
    """The PowerPC instructions the sample uses, by their assembler names and operand order."""

    def _d_form(self, opcode, register, base, immediate):
        self.longs(opcode << 26 | register << 21 | base << 16 | immediate & 0xFFFF)

    def _x_form(self, source, target, b, extended):
        self.longs(31 << 26 | source << 21 | target << 16 | b << 11 | extended << 1)

    def _branch(self, word, label, mask):
        def patch(out, at, distance):
            struct.pack_into(">I", out, at, word | distance & mask)
        self.ref(label, patch)
        self.longs(word)

    def addi(self, rt, ra, value):
        self._d_form(14, rt, ra, value)

    def addis(self, rt, ra, value):
        self._d_form(15, rt, ra, value)

    def li(self, rt, value):
        self.addi(rt, 0, value)

    def addic_(self, rt, ra, value):
        self._d_form(13, rt, ra, value)

    def mulli(self, rt, ra, value):
        self._d_form(7, rt, ra, value)

    def cmpwi(self, ra, value):
        self._d_form(11, 0, ra, value)

    def lwz(self, rt, offset, ra):
        self._d_form(32, rt, ra, offset)

    def lhz(self, rt, offset, ra):
        self._d_form(40, rt, ra, offset)

    def stw(self, rs, offset, ra):
        self._d_form(36, rs, ra, offset)

    def stwu(self, rs, offset, ra):
        self._d_form(37, rs, ra, offset)

    def subf(self, rt, ra, rb):
        self._x_form(rt, ra, rb, 40)

    def srawi(self, ra, rs, shift):
        self._x_form(rs, ra, shift, 824)

    def mr(self, ra, rs):
        self._x_form(rs, ra, rs, 444)

    def mflr(self, rt):
        self._x_form(rt, 8, 0, 339)

    def mtctr(self, rs):
        self._x_form(rs, 9, 0, 467)

    def bctrl(self):
        self.longs(0x4E800421)

    def mtlr(self, rs):
        self._x_form(rs, 8, 0, 467)

    def lwzx(self, rt, ra, rb):
        self._x_form(rt, ra, rb, 23)

    def blr(self):
        self.longs(0x4E800020)

    def bctr(self):
        self.longs(0x4E800420)

    def b(self, label):
        self._branch(0x48000000, label, 0x3FFFFFC)

    def bl(self, label):
        self._branch(0x48000001, label, 0x3FFFFFC)

    def bge(self, label):
        self._branch(0x40800000, label, 0xFFFC)

    def beq(self, label):
        self._branch(0x41820000, label, 0xFFFC)

    def bne(self, label):
        self._branch(0x40820000, label, 0xFFFC)

    def call(self, name):
        """Call an import through its glue, then restore r2, which the callee's transition vector replaced."""
        self.bl(name)
        self.lwz(2, 20, 1)

    def glue(self, name, slot):
        """What the linker adds for an import: a jump through the transition vector in its data slot."""
        self.label(name)
        self.lwz(12, slot, 2)
        self.stw(2, 20, 1)
        self.lwz(0, 0, 12)
        self.lwz(2, 4, 12)
        self.mtctr(0)
        self.bctr()


PPC_IMPORTS = ("InitGraf", "InitFonts", "InitWindows", "NewCWindow", "SetPort", "PaintRect", "SetRect", "FrameRect",
               "GetNextEvent", "InvertRect", "ExitToShell")
TRANSITION_VECTOR_SIZE = 8
QUICKDRAW_GLOBALS_SIZE = 256


def _ppc_data():
    """The data section, which r2 points at (main's transition vector, a slot for each import, then
    constants and variables), and the offset of each named item in it."""
    data = bytearray(TRANSITION_VECTOR_SIZE + 4 * len(PPC_IMPORTS))
    offsets = {name: TRANSITION_VECTOR_SIZE + 4 * i for i, name in enumerate(PPC_IMPORTS)}
    for name, value in (("window", _rect(WINDOW)), ("painted", _rect(PAINTED)), ("title", TITLE),
                        ("square", bytes(8)), ("event", bytes(16)), ("globals", bytes(QUICKDRAW_GLOBALS_SIZE))):
        offsets[name] = len(data)
        data += value + bytes(-len(value) % 4)
    offsets["thePort"] = offsets["globals"] + QUICKDRAW_GLOBALS_SIZE - 4
    return bytes(data), offsets


def ppc_program():
    data, offsets = _ppc_data()
    c = _PpcCode()
    c.mflr(0)
    c.stw(0, 8, 1)
    c.stwu(1, -64, 1)
    c.addi(3, 2, offsets["thePort"])
    c.call("InitGraf")
    c.call("InitFonts")
    c.call("InitWindows")
    c.li(3, 0)
    c.addi(4, 2, offsets["window"])
    c.addi(5, 2, offsets["title"])
    c.li(6, 1)
    c.li(7, 0)
    c.li(8, -1)
    c.li(9, 1)
    c.li(10, 0)
    c.call("NewCWindow")
    c.call("SetPort")
    c.addi(3, 2, offsets["painted"])
    c.call("PaintRect")
    c.li(31, 4)
    c.label("square")
    c.mulli(30, 31, 40)
    c.addi(30, 30, 20)
    c.li(29, 200)
    c.subf(29, 30, 29)
    c.srawi(29, 29, 1)
    c.addi(3, 2, offsets["square"])
    c.mr(4, 30)
    c.mr(5, 29)
    c.addi(6, 30, 30)
    c.addi(7, 29, 30)
    c.call("SetRect")
    c.addi(3, 2, offsets["square"])
    c.call("FrameRect")
    c.addic_(31, 31, -1)
    c.bge("square")
    c.label("event")
    c.li(3, -1)
    c.addi(4, 2, offsets["event"])
    c.call("GetNextEvent")
    c.lhz(3, offsets["event"], 2)
    c.cmpwi(3, MOUSE_DOWN)
    c.bne("not_mouse")
    c.addi(3, 2, offsets["painted"])
    c.call("InvertRect")
    c.b("event")
    c.label("not_mouse")
    c.cmpwi(3, KEY_DOWN)
    c.bne("event")
    c.call("ExitToShell")
    c.b("event")
    for name in PPC_IMPORTS:
        c.glue(name, offsets[name])
    libraries = [ImportLibrary("InterfaceLib", [ImportSymbol(name) for name in PPC_IMPORTS])]
    relocations = [relocate(RELOCATE_CODE), relocate(RELOCATE_DATA), relocate(RELOCATE_IMPORTS, len(PPC_IMPORTS))]
    return _disk_image(pef(c.finish(), data, libraries, relocations), resource_fork([(b"SMPL", 0, b"\0Sample")]))


DATA_SECTION = 1
NO_SECTION = -1
FUNCTION_SYMBOL, WEAK_SYMBOL, WEAK_LIBRARY = 2, 0x80, 0x40 << 24
RELOCATE_CODE, RELOCATE_DATA, RELOCATE_VECTORS, RELOCATE_IMPORTS = 0x4000, 0x4200, 0x4600, 0x4A00

ImportLibrary = namedtuple("ImportLibrary", "name symbols options", defaults=(0,))
ImportSymbol = namedtuple("ImportSymbol", "name kind", defaults=(FUNCTION_SYMBOL,))


def relocate(kind, count=1):
    return kind | count - 1


ExportedSymbol = namedtuple("ExportedSymbol", "name kind value section", defaults=(DATA_SECTION,))


def _export_tables(exports, strings):
    """A hash table with one chain, the names' lengths and the symbols; the names join the strings."""
    keys, symbols = b"", b""
    for export in exports:
        keys += struct.pack(">HH", len(export.name), 0)
        symbols += struct.pack(">IIh", export.kind << 24 | len(strings), export.value, export.section)
        strings += export.name.encode()
    return struct.pack(">I", len(exports) << 18) + keys + symbols


def pef(code, data, libraries, relocations, main=0, init=None, term=None, exports=()):
    """A PEF container; main, init and term are the offsets of their transition vectors in the data."""
    strings, library_table, symbols, symbol_count = bytearray(), b"", b"", 0
    for library in libraries:
        library_table += struct.pack(">6I", len(strings), 0, 0, len(library.symbols), symbol_count, library.options)
        strings += library.name.encode() + b"\0"
        for symbol in library.symbols:
            symbols += struct.pack(">I", symbol.kind << 24 | len(strings))
            strings += symbol.name.encode() + b"\0"
        symbol_count += len(library.symbols)
    export_tables = _export_tables(exports, strings)
    strings += bytes(-len(strings) % 4)
    relocations = relocations + [0] * (len(relocations) % 2)
    relocations_at = 56 + len(library_table) + len(symbols) + 12
    strings_at = relocations_at + 2 * len(relocations)
    loader = b"".join(struct.pack(">iI", NO_SECTION if at is None else DATA_SECTION, at or 0) for at in (main, init, term))
    loader += struct.pack(">8I", len(libraries), symbol_count, 1, relocations_at, strings_at, strings_at + len(strings), 0, len(exports))
    loader += library_table + symbols + struct.pack(">HHII", DATA_SECTION, 0, len(relocations), 0)
    loader += struct.pack(f">{len(relocations)}H", *relocations) + strings + export_tables
    header = b"Joy!peffpwpc" + struct.pack(">5I2HI", 1, 0, 0, 0, 0, 3, 2, 0)[:28]
    body, position = b"", len(header) + 3 * 28
    for kind, section in ((0, code), (1, data), (4, loader)):
        header += struct.pack(">iIIIII4B", -1, 0, len(section), len(section), len(section), position, kind, 1, 4, 0)
        section += bytes(-len(section) % 16)
        body += section
        position += len(section)
    return header + body


FRAGMENT_LIBRARIES = (
    ImportLibrary("InterfaceLib", (
        ImportSymbol("TickCount"), ImportSymbol("InitCursor"), ImportSymbol("GetNextEvent"), ImportSymbol("ExitToShell"),
        ImportSymbol("HideCursor"), ImportSymbol("ShowCursor"), ImportSymbol("Button"),
        ImportSymbol("ObscureCursor", FUNCTION_SYMBOL | WEAK_SYMBOL),
        ImportSymbol("NoSuchSymbol", FUNCTION_SYMBOL | WEAK_SYMBOL))),
    ImportLibrary("SecondLib", (ImportSymbol("TickCount"),)),
    ImportLibrary("AbsentLib", (ImportSymbol("NoSuchCall"),), WEAK_LIBRARY),
)


TRACEBACK_TABLE = (0, 0x00092041, 0x80010000, 0x00000010, 0x00044A4B, 0x4C4D4142)


def _framed(c, label, body):
    c.label(label)
    c.mflr(0)
    c.stw(0, 8, 1)
    c.stwu(1, -64, 1)
    body()
    c.addi(1, 1, 64)
    c.lwz(0, 8, 1)
    c.mtlr(0)
    c.blr()
    c.longs(*TRACEBACK_TABLE)


def ppc_fragment_program():
    """A program with initialisation and termination routines, unused code before its first function, a
    traceback table (words that are no instructions) after each function, weak imports with and without an
    implementation, one name from two libraries, and a switch without a bound.

    It draws nothing; what it did is in the trace of its calls. A key makes main return and a click calls
    ExitToShell."""
    slots = [(library.name, symbol.name) for library in FRAGMENT_LIBRARIES for symbol in library.symbols]
    vectors = ("main", "init", "term")
    cases = ("case0", "case1")
    offsets = {slot: TRANSITION_VECTOR_SIZE * len(vectors) + 4 * i for i, slot in enumerate(slots)}
    table_pointer = TRANSITION_VECTOR_SIZE * len(vectors) + 4 * len(slots)
    table = table_pointer + 4
    event = table + 4 * len(cases)

    c = _PpcCode()
    c.label("unused")
    c.li(3, 0)
    c.blr()

    def call(library, name):
        c.call((library, name))

    def init():
        call("InterfaceLib", "InitCursor")
        c.li(3, 0)

    def call_if_present(library, name):
        c.lwz(3, offsets[library, name], 2)
        c.cmpwi(3, 0)
        c.beq(f"without {name}")
        call(library, name)
        c.label(f"without {name}")

    def main():
        call("InterfaceLib", "TickCount")
        call("SecondLib", "TickCount")
        call_if_present("InterfaceLib", "ObscureCursor")
        call_if_present("InterfaceLib", "NoSuchSymbol")
        call_if_present("AbsentLib", "NoSuchCall")
        c.li(3, 4)
        c.lwz(4, table_pointer, 2)
        c.lwzx(4, 4, 3)
        c.mtctr(4)
        c.bctr()
        c.label("case0")
        call("InterfaceLib", "HideCursor")
        c.label("case1")
        call("InterfaceLib", "ShowCursor")
        c.label("event")
        c.li(3, -1)
        c.addi(4, 2, event)
        call("InterfaceLib", "GetNextEvent")
        c.lhz(3, event, 2)
        c.cmpwi(3, KEY_DOWN)
        c.beq("return")
        c.cmpwi(3, MOUSE_DOWN)
        c.bne("event")
        call("InterfaceLib", "ExitToShell")
        c.label("return")

    _framed(c, "main", main)
    _framed(c, "init", init)
    _framed(c, "term", lambda: call("InterfaceLib", "Button"))
    for slot in slots:
        c.glue(slot, offsets[slot])
    code = c.finish()
    data = b"".join(struct.pack(">II", c.labels[name], 0) for name in vectors) + bytes(4 * len(slots))
    data += struct.pack(">I", table) + b"".join(struct.pack(">I", c.labels[name]) for name in cases) + bytes(16)
    relocations = [relocate(RELOCATE_VECTORS, len(vectors)), relocate(RELOCATE_IMPORTS, len(slots)),
                   relocate(RELOCATE_DATA), relocate(RELOCATE_CODE, len(cases))]
    init_at, term_at = (TRANSITION_VECTOR_SIZE * vectors.index(name) for name in ("init", "term"))
    return _disk_image(pef(code, data, FRAGMENT_LIBRARIES, relocations, 0, init_at, term_at),
                       resource_fork([(b"SMPL", 0, b"\0Sample")]))


LOADABLE_LIBRARIES = (
    ImportLibrary("InterfaceLib", (ImportSymbol("BitNot"), ImportSymbol("InitCursor"), ImportSymbol("Button"),
                                   ImportSymbol("NoSuchSymbol", FUNCTION_SYMBOL | WEAK_SYMBOL))),
)
LOADABLE_COUNTER = 100
LOADABLE_DATA_SYMBOL = 1
REEXPORTED_IMPORT = -3
FRAGMENT_TYPE, UNDECLARED_TYPE = b"PFRG", b"OTHR"
WORKING_FRAGMENT, FAILING_FRAGMENT = 128, 129
REFERENCE_FRAGMENT, FIND_FRAGMENT, PRIVATE_FRAGMENT = 1, 2, 5


def loadable_fragment(init_result=0):
    """A container that a program keeps in a resource. Main adds its argument to a counter in the fragment's own
    data and returns it. The initialisation routine reports the length in its init block through BitNot."""
    slots = [symbol.name for symbol in LOADABLE_LIBRARIES[0].symbols]
    vectors = ("main", "init", "term", "exported")
    slots_at = TRANSITION_VECTOR_SIZE * len(vectors)
    offsets = {slot: slots_at + 4 * i for i, slot in enumerate(slots)}
    counter_pointer = slots_at + 4 * len(slots)
    counter = counter_pointer + 4
    c = _PpcCode()

    def add():
        c.lwz(5, counter_pointer, 2)
        c.lwz(4, 0, 5)
        c.subf(3, 3, 4)
        c.stw(3, 0, 5)

    def init():
        c.lwz(3, 20, 3)
        c.call("BitNot")
        c.li(3, init_result)

    _framed(c, "main", add)
    _framed(c, "init", init)
    _framed(c, "term", lambda: c.call("Button"))
    _framed(c, "exported", lambda: c.lwz(3, offsets["NoSuchSymbol"], 2))
    for slot in slots:
        c.glue(slot, offsets[slot])
    code = c.finish()
    data = b"".join(struct.pack(">II", c.labels[name], 0) for name in vectors) + bytes(4 * len(slots))
    data += struct.pack(">II", counter, LOADABLE_COUNTER)
    relocations = [relocate(RELOCATE_VECTORS, len(vectors)), relocate(RELOCATE_IMPORTS, len(slots)), relocate(RELOCATE_DATA)]
    exports = (ExportedSymbol("WeakAddress", FUNCTION_SYMBOL, TRANSITION_VECTOR_SIZE * vectors.index("exported")),
               ExportedSymbol("Counter", LOADABLE_DATA_SYMBOL, counter),
               ExportedSymbol("Negate", FUNCTION_SYMBOL, slots.index("BitNot"), REEXPORTED_IMPORT))
    init_at, term_at = (TRANSITION_VECTOR_SIZE * vectors.index(name) for name in ("init", "term"))
    return pef(code, data, LOADABLE_LIBRARIES, relocations, 0, init_at, term_at, exports)


LOADER_IMPORTS = ("Get1Resource", "HLock", "GetMemFragment", "CloseConnection", "FindSymbol", "BitNot", "ExitToShell")


class _FragmentLoader:
    """Assembles a program that loads fragments; `expected` collects what each `report` must show."""

    def __init__(self):
        self.c, self.expected, self.data = _PpcCode(), [], bytearray(TRANSITION_VECTOR_SIZE + 4 * len(LOADER_IMPORTS))
        self.slots = {name: TRANSITION_VECTOR_SIZE + 4 * i for i, name in enumerate(LOADER_IMPORTS)}

    def variable(self, content=bytes(4)):
        at = len(self.data)
        self.data += content + bytes(-len(content) % 4)
        return at

    def string(self, text):
        return self.variable(bytes([len(text)]) + text.encode())

    def report(self, expected):
        self.c.call("BitNot")
        self.expected.append(expected & 0xFFFFFFFF)

    def report_variable(self, variable, expected):
        self.c.lwz(3, variable, 2)
        self.report(expected)

    def load(self, resource_type, number, length, flags, result, connection, main, message, message_base=2):
        self.c.lwz(3, self.variable(resource_type), 2)
        self.c.li(4, number)
        self.c.call("Get1Resource")
        self.c.mr(31, 3)
        self.c.call("HLock")
        self.c.lwz(3, 0, 31)
        self.c.li(4, length)
        self.c.addi(5, 2, self.string("Loaded"))
        self.c.li(6, flags)
        self.c.addi(7, 2, connection)
        self.c.addi(8, 2, main)
        self.c.addi(9, message_base, message)
        self.c.call("GetMemFragment")
        self.report(result)

    def call_vector(self, variable, argument, result):
        self.c.lwz(12, variable, 2)
        self.c.li(3, argument)
        self.c.bl("pointer call")
        self.c.lwz(2, 20, 1)
        self.report(result)

    def close(self, connection, result):
        self.c.addi(3, 2, connection)
        self.c.call("CloseConnection")
        self.report(result)

    def find(self, connection, name, address, kind, result):
        self.c.lwz(3, connection, 2)
        self.c.addi(4, 2, self.string(name))
        self.c.addi(5, 2, address)
        self.c.addi(6, 2, kind)
        self.c.call("FindSymbol")
        self.report(result)

    def finish(self):
        for name in LOADER_IMPORTS:
            self.c.glue(name, self.slots[name])
        self.c.label("pointer call")
        self.c.longs(0x800C0000, 0x90410014, 0x7C0903A6, 0x804C0004, 0x4E800420)
        libraries = [ImportLibrary("InterfaceLib", [ImportSymbol(name) for name in LOADER_IMPORTS])]
        relocations = [relocate(RELOCATE_VECTORS), relocate(RELOCATE_IMPORTS, len(LOADER_IMPORTS))]
        return pef(self.c.finish(), bytes(self.data), libraries, relocations)


FORMAT_ERROR, NO_LIBRARY_ERROR, NO_SYMBOL_ERROR, CONNECTION_ERROR, INIT_ERROR = -2806, -2804, -2802, -2801, -2821


LAST_WORD = 30


def ppc_fragment_loader_program():
    """A program that loads fragments from its resources, and the values it reports through BitNot in order.
    The fragments report too: their initialisation routine the length it was given.

    The register LAST_WORD points at the last word of the address space: a string there goes on at address 0."""
    working, failing = loadable_fragment(), loadable_fragment(init_result=7)
    size = len(working)
    p = _FragmentLoader()
    first, first_main, second, second_main, shared, shared_main, again, again_main, message, address, kind = (
        p.variable() for _ in range(11))

    p.c.mflr(0)
    p.c.stw(0, 8, 1)
    p.c.stwu(1, -64, 1)

    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, FIND_FRAGMENT, NO_LIBRARY_ERROR, first, first_main, message)
    p.report_variable(message, int.from_bytes(b"\x06Loa", "big"))

    p.expected.append(size)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, PRIVATE_FRAGMENT, 0, first, first_main, message)
    p.call_vector(first_main, -5, LOADABLE_COUNTER + 5)
    p.call_vector(first_main, -5, LOADABLE_COUNTER + 10)

    p.expected.append(size)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, PRIVATE_FRAGMENT, 0, second, second_main, message)
    p.call_vector(second_main, -1, LOADABLE_COUNTER + 1)

    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, FIND_FRAGMENT, NO_LIBRARY_ERROR, shared, shared_main, message)
    p.expected.append(size)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, REFERENCE_FRAGMENT, 0, shared, shared_main, message)
    p.call_vector(shared_main, -2, LOADABLE_COUNTER + 2)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, REFERENCE_FRAGMENT, 0, again, again_main, message)
    p.call_vector(again_main, -2, LOADABLE_COUNTER + 4)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, size, FIND_FRAGMENT, 0, again, again_main, message)
    p.call_vector(again_main, -2, LOADABLE_COUNTER + 6)

    p.find(first, "Counter", address, kind, 0)
    p.c.lwz(3, address, 2)
    p.c.lwz(3, 0, 3)
    p.report(LOADABLE_COUNTER + 10)
    p.report_variable(kind, LOADABLE_DATA_SYMBOL << 24)
    p.find(first, "WeakAddress", address, kind, 0)
    p.report_variable(kind, FUNCTION_SYMBOL << 24)
    p.call_vector(address, 1, 0)
    p.find(first, "Negate", address, kind, 0)
    p.expected.append(7)
    p.call_vector(address, 7, ~7)
    p.find(first, "counter", address, kind, NO_SYMBOL_ERROR)

    p.c.addis(LAST_WORD, 0, 0x100)
    p.c.addi(LAST_WORD, LAST_WORD, -4)
    wrapping_name = p.string("Counter")
    for offset in (0, 4):
        p.c.lwz(4, wrapping_name + offset, 2)
        p.c.stw(4, offset, LAST_WORD)
    p.c.lwz(3, first, 2)
    p.c.mr(4, LAST_WORD)
    p.c.addi(5, 2, address)
    p.c.addi(6, 2, kind)
    p.c.call("FindSymbol")
    p.report(0)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, 60, REFERENCE_FRAGMENT, FORMAT_ERROR, again, again_main, 0, LAST_WORD)
    for offset, text in ((0, b"\x06Loa"), (4, b"dedr")):
        p.c.lwz(3, offset, LAST_WORD)
        p.report(int.from_bytes(text, "big"))

    p.close(second, 0)
    p.find(second, "Counter", address, kind, CONNECTION_ERROR)
    p.close(second, CONNECTION_ERROR)
    p.close(shared, 0)
    p.call_vector(shared_main, -2, LOADABLE_COUNTER + 8)
    p.close(shared, 0)
    p.close(shared, CONNECTION_ERROR)
    p.call_vector(first_main, -5, LOADABLE_COUNTER + 15)

    p.expected.append(len(failing))
    p.load(FRAGMENT_TYPE, FAILING_FRAGMENT, len(failing), REFERENCE_FRAGMENT, INIT_ERROR, second, second_main, message)
    p.report_variable(second_main, 0)
    p.load(UNDECLARED_TYPE, 128, 8, REFERENCE_FRAGMENT, FORMAT_ERROR, second, second_main, message)
    p.load(FRAGMENT_TYPE, WORKING_FRAGMENT, 60, REFERENCE_FRAGMENT, FORMAT_ERROR, second, second_main, message)
    p.c.call("ExitToShell")

    resources = [(b"SMPL", 0, b"\0Sample"), (FRAGMENT_TYPE, WORKING_FRAGMENT, working), (FRAGMENT_TYPE, FAILING_FRAGMENT, failing),
                 (UNDECLARED_TYPE, 128, b"no fragment")]
    return _disk_image(p.finish(), resource_fork(resources)), p.expected


if __name__ == "__main__":
    os.makedirs(sys.argv[1], exist_ok=True)
    for name, program in (("sample68k.dsk", m68k_program), ("sampleppc.dsk", ppc_program)):
        with open(os.path.join(sys.argv[1], name), "wb") as out:
            out.write(program())
        print(os.path.join(sys.argv[1], name))
