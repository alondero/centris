"""Two tiny original Macintosh programs, one 68k and one PowerPC, assembled here so that tests can
take a whole program through the build without anyone's copy of a real one.

Both do the same thing: open a window, paint a rectangle, frame five squares at computed positions,
then invert the rectangle on each mouse click and quit on a key.
"""
import os
import struct
import sys

import machfs

from tests.test_library import resource_fork

SCREEN = (640, 480)
WINDOW = (20, 50, 400, 300)         # left, top, right, bottom on the screen
PAINTED = (250, 150, 300, 200)      # in the window
SQUARES = [(x, (200 - x) >> 1, x + 30, ((200 - x) >> 1) + 30) for x in range(20, 220, 40)]
DESKTOP, WHITE, BLACK = (128, 128, 128), (255, 255, 255), (0, 0, 0)


def expected_rgb(inverted=False):
    """The screen as rows of RGB bytes, worked out from the drawing calls and not from a screenshot."""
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
    """Machine code with labels: `ref` leaves a gap that `finish` fills from the label's distance."""

    def __init__(self):
        self.out, self.labels, self.refs = bytearray(), {}, []

    def words(self, *values):
        self.out += b"".join(struct.pack(">H", v & 0xFFFF) for v in values)

    def longs(self, *values):
        self.out += b"".join(struct.pack(">I", v & 0xFFFFFFFF) for v in values)

    def label(self, name, data=b""):
        self.labels[name] = len(self.out)
        self.out += data

    def ref(self, label, patch):
        self.refs.append((len(self.out), label, patch))

    def finish(self):
        for at, label, patch in self.refs:
            patch(self.out, at, self.labels[label] - at)
        return bytes(self.out)


def m68k_program():
    c = _Code()

    def pc_rel(opcode, label):                  # an opcode with a 16-bit displacement from its extension word
        c.words(opcode)
        c.ref(label, lambda out, at, distance: struct.pack_into(">h", out, at, distance))
        c.words(0)

    square, event = -0x100, -0x200              # A5-relative variables
    c.words(0x486D, -4, 0xA86E)                 # pea -4(a5); _InitGraf
    c.words(0xA8FE, 0xA912)                     # _InitFonts; _InitWindows
    c.words(0x42A7, 0x42A7)                     # room for the result; wStorage = nil
    pc_rel(0x487A, "window")                    # pea window(pc)
    pc_rel(0x487A, "title")
    c.words(0x3F3C, 0x0100, 0x4267)             # visible; procID 0
    c.words(0x4878, -1, 0x3F3C, 0x0100, 0x42A7)     # behind = -1; goAway; refCon 0
    c.words(0xA913, 0xA873)                     # _NewWindow; _SetPort takes its result
    pc_rel(0x487A, "painted")
    c.words(0xA8A2)                             # _PaintRect
    c.words(0x7E04)                             # moveq #4,d7
    c.label("square")
    c.words(0x3007, 0xC0FC, 40, 0x0640, 20)     # move.w d7,d0; mulu #40,d0; addi.w #20,d0
    c.words(0x323C, 200, 0x9240, 0xE241)        # move.w #200,d1; sub.w d0,d1; asr.w #1,d1
    c.words(0x486D, square, 0x3F00, 0x3F01)     # pea square(a5); left; top
    c.words(0x0640, 30, 0x3F00, 0x0641, 30, 0x3F01, 0xA8A7)     # right; bottom; _SetRect
    c.words(0x486D, square, 0xA8A1)             # _FrameRect
    pc_rel(0x51CF, "square")                    # dbra d7,square
    c.label("event")
    c.words(0x4267, 0x3F3C, -1, 0x486D, event, 0xA970, 0x4A5F)  # _GetNextEvent; tst.w (sp)+
    c.words(0x0C6D, 1, event)                   # cmpi.w #mouseDown,event(a5)
    pc_rel(0x6600, "not_mouse")                 # bne
    pc_rel(0x487A, "painted")
    c.words(0xA8A4)                             # _InvertRect
    pc_rel(0x6000, "event")                     # bra
    c.label("not_mouse")
    c.words(0x0C6D, 3, event)                   # cmpi.w #keyDown,event(a5)
    pc_rel(0x6600, "event")
    c.words(0xA9F4)                             # _ExitToShell
    c.label("window", _rect(WINDOW))
    c.label("painted", _rect(PAINTED))
    c.label("title", TITLE)
    code = c.finish()
    jump_table = struct.pack(">4H", 0, 0x3F3C, 1, 0xA9F0)
    code0 = struct.pack(">4I", 0x20 + len(jump_table), 0x400, len(jump_table), 0x20) + jump_table
    return _disk_image(b"", resource_fork([(b"CODE", 0, code0), (b"CODE", 1, struct.pack(">HH", 0, 1) + code)]))


PPC_IMPORTS = ("InitGraf", "InitFonts", "InitWindows", "NewCWindow", "SetPort", "PaintRect", "SetRect", "FrameRect",
               "GetNextEvent", "InvertRect", "ExitToShell")


def ppc_program():
    c = _Code()
    # The data section starts with main's transition vector, then a slot for each import. r2 points at its start.
    data = bytearray(8 + 4 * len(PPC_IMPORTS))
    offsets = {}
    for name, value in (("window", _rect(WINDOW)), ("painted", _rect(PAINTED)), ("title", TITLE),
                        ("square", bytes(8)), ("event", bytes(16)), ("globals", bytes(256))):
        offsets[name] = len(data)
        data += value + bytes(-len(value) % 4)

    def d(op, rt, ra, imm):
        c.longs(op << 26 | rt << 21 | ra << 16 | imm & 0xFFFF)

    def x(rs, ra, rb, xo):
        c.longs(31 << 26 | rs << 21 | ra << 16 | rb << 11 | xo << 1)

    def li(rt, value):
        d(14, rt, 0, value)

    def address(rt, name):                      # addi rt,r2,offset
        d(14, rt, 2, offsets[name] + (252 if name == "globals" else 0))

    def patch_branch(mask):
        def patch(out, at, distance):
            struct.pack_into(">I", out, at, struct.unpack_from(">I", out, at)[0] | distance & mask)
        return patch

    def branch(word, label, mask=0xFFFC):
        c.ref(label, patch_branch(mask))
        c.longs(word)

    def call(name):
        branch(0x48000001, name, 0x3FFFFFC)     # bl glue
        d(32, 2, 1, 20)                         # lwz r2,20(r1)

    c.longs(0x7C0802A6, 0x90010008, 0x9421FFC0)     # mflr r0; stw r0,8(r1); stwu r1,-64(r1)
    address(3, "globals")
    call("InitGraf")
    call("InitFonts")
    call("InitWindows")
    li(3, 0)
    address(4, "window")
    address(5, "title")
    for register, value in ((6, 1), (7, 0), (8, -1), (9, 1), (10, 0)):
        li(register, value)
    call("NewCWindow")
    call("SetPort")
    address(3, "painted")
    call("PaintRect")
    li(31, 4)
    c.label("square")
    d(7, 30, 31, 40)                            # mulli r30,r31,40
    d(14, 30, 30, 20)                           # addi r30,r30,20
    li(29, 200)
    x(29, 30, 29, 40)                           # subf r29,r30,r29
    x(29, 29, 1, 824)                           # srawi r29,r29,1
    address(3, "square")
    x(30, 4, 30, 444)                           # mr r4,r30
    x(29, 5, 29, 444)                           # mr r5,r29
    d(14, 6, 30, 30)
    d(14, 7, 29, 30)
    call("SetRect")
    address(3, "square")
    call("FrameRect")
    d(13, 31, 31, -1)                           # addic. r31,r31,-1
    branch(0x40800000, "square")                # bge
    c.label("event")
    li(3, -1)
    address(4, "event")
    call("GetNextEvent")
    d(40, 3, 2, offsets["event"])               # lhz r3,event(r2)
    d(11, 0, 3, 1)                              # cmpwi r3,mouseDown
    branch(0x40820000, "not_mouse")             # bne
    address(3, "painted")
    call("InvertRect")
    branch(0x48000000, "event", 0x3FFFFFC)      # b
    c.label("not_mouse")
    d(11, 0, 3, 3)                              # cmpwi r3,keyDown
    branch(0x40820000, "event")
    call("ExitToShell")
    branch(0x48000000, "event", 0x3FFFFFC)
    for i, name in enumerate(PPC_IMPORTS):      # the linker's glue: jump through the import's transition vector
        c.label(name)
        d(32, 12, 2, 8 + 4 * i)
        c.longs(0x90410014, 0x800C0000, 0x804C0004, 0x7C0903A6, 0x4E800420)
    pef = _pef(c.finish(), bytes(data))
    return _disk_image(pef, resource_fork([(b"SMPL", 0, b"\0Sample")]))


def _pef(code, data):
    strings, symbols = bytearray(b"InterfaceLib\0"), b""
    for name in PPC_IMPORTS:
        symbols += struct.pack(">I", 2 << 24 | len(strings))
        strings += name.encode() + b"\0"
    # main's vector (one code address, one data address), then a run of imports
    relocations = struct.pack(">4H", 0x4000, 0x4200, 0x4A00 | len(PPC_IMPORTS) - 1, 0)
    relocations_at = 56 + 24 + len(symbols) + 12
    strings_at = relocations_at + len(relocations)
    loader = struct.pack(">iIiIiI", 1, 0, -1, 0, -1, 0)
    loader += struct.pack(">8I", 1, len(PPC_IMPORTS), 1, relocations_at, strings_at, strings_at + len(strings), 0, 0)
    loader += struct.pack(">6I", 0, 0, 0, len(PPC_IMPORTS), 0, 0) + symbols
    loader += struct.pack(">HHII", 1, 0, 3, 0) + relocations + strings
    header = b"Joy!peffpwpc" + struct.pack(">5I2HI", 1, 0, 0, 0, 0, 3, 2, 0)[:28]
    body, position = b"", len(header) + 3 * 28
    for kind, section in ((0, code), (1, data), (4, loader)):
        section += bytes(-len(section) % 16)
        header += struct.pack(">iIIIII4B", -1, 0, len(section), len(section), len(section), position, kind, 1, 4, 0)
        body += section
        position += len(section)
    return header + body


if __name__ == "__main__":
    # python -m tests.sample_programs FOLDER: write the disk images, for `centris new --source`
    os.makedirs(sys.argv[1], exist_ok=True)
    for name, program in (("sample68k.dsk", m68k_program), ("sampleppc.dsk", ppc_program)):
        with open(os.path.join(sys.argv[1], name), "wb") as out:
            out.write(program())
        print(os.path.join(sys.argv[1], name))
