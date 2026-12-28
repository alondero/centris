"""What an Android app carries instead of the original: a recipe that makes the game's files from the player's copy.

It names the forks to find in the copy by size and CRC, and lists every file as pieces of those forks and
bytes that only the build knows, such as relocated addresses. `OriginalImporter.java` follows it on the device.
"""
import os
import struct
import zlib

from .formats import archive
from .gen import ORIGINAL_BIN
from .import_original import ORIGINAL_DAT

MAGIC = b"CREC"
KEY_BYTES = 8
INDEX_STEP = 4
SHORTEST_RESUMED = 4


class RecipeError(Exception):
    pass


def shared_length(a, at, b, start):
    """How many bytes a[at:] and b[start:] have in common at their beginning."""
    limit = min(len(a) - at, len(b) - start)
    length, step = 0, 32
    while length < limit:
        size = min(step, limit - length)
        if a[at + length:at + length + size] == b[start + length:start + length + size]:
            length += size
            step = min(step * 2, 65536)
        elif size == 1:
            break
        else:
            limit, step = min(limit, length + size), max(1, size // 2)
    return length


def index_pieces(pieces):
    index = {}
    for number, piece in enumerate(pieces):
        for at in range(0, len(piece) - KEY_BYTES + 1, INDEX_STEP):
            index.setdefault(piece[at:at + KEY_BYTES], (number, at))
    return index


def steps(content, pieces, index):
    """content as (own bytes, piece number, offset, length) steps."""
    out, own_from, at = [], 0, 0
    resume = None
    while at < len(content):
        found = None
        if resume:
            number, delta = resume
            if 0 <= at + delta < len(pieces[number]):
                length = shared_length(content, at, pieces[number], at + delta)
                if length >= min(SHORTEST_RESUMED, len(content) - at):
                    found = number, at + delta, length
        if not found and content[at:at + KEY_BYTES] in index:
            number, start = index[content[at:at + KEY_BYTES]]
            found = number, start, shared_length(content, at, pieces[number], start)
        if not found:
            at += 1
            continue
        number, start, length = found
        out.append((content[own_from:at], number, start, length))
        resume = number, start - at
        at += length
        own_from = at
    if own_from < len(content):
        out.append((content[own_from:], 0, 0, 0))
    return out


def packed_file(name, content, replace, listed):
    path = name.encode("utf-8")
    out = [struct.pack(">H", len(path)), path, struct.pack(">?II", replace, len(content), zlib.crc32(content))]
    for own, number, start, length in listed:
        out += [struct.pack(">I", len(own)), own, struct.pack(">III", number, start, length)]
    return b"".join(out)


def read(path):
    with open(path, "rb") as f:
        return f.read()


def imported_files(game):
    """{path in the app's folder: content} of what importing the original has to make, original.dat last."""
    files, documents = {}, os.path.join(game.build_dir, "files")
    for folder, _, names in os.walk(documents):
        for name in sorted(names):
            full = os.path.join(folder, name)
            files[f"{game.data_dir}/{os.path.relpath(full, documents).replace(os.sep, '/')}"] = read(full)
    files[ORIGINAL_DAT] = read(os.path.join(game.build_dir, "gen", ORIGINAL_BIN))
    return files


def program_forks(game):
    """The files holding the application's own forks."""
    return [p for p in (os.path.join(game.build_dir, n) for n in ("app.rsrc", "app.data")) if os.path.exists(p)]


def make_recipe(game, source):
    """The recipe, not yet compressed, for a game generated without its original."""
    forks = {fork for file in archive.unpack(source) for fork in (file.data, file.rsrc) if fork}
    files = imported_files(game)
    pieces = [fork for fork in map(read, program_forks(game)) if fork in forks or game.source.extract]
    if not pieces:
        raise RecipeError(f"the application's own bytes are not a file of {source}, so the app could not find them in the player's copy")
    index = index_pieces(pieces)
    body = []
    for name, content in files.items():
        if content in forks:
            if content not in pieces:
                pieces.append(content)
            listed = [(b"", pieces.index(content), 0, len(content))]
        else:
            listed = steps(content, pieces, index)
        body.append(packed_file(name, content, name == ORIGINAL_DAT, listed))
    head = MAGIC + struct.pack(">I", len(pieces)) + b"".join(struct.pack(">II", len(p), zlib.crc32(p)) for p in pieces)
    return head + struct.pack(">I", len(body)) + b"".join(body)
