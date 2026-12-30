"""Getting a Macintosh application out of the container it was distributed in.

Classic Mac files have two forks (data and resource) plus a type and creator code, none of which
survive on other file systems, so programs come wrapped: StuffIt archives, DiskCopy floppy images
and partitioned CD-ROM images holding an HFS volume (also as raw CD sectors), AppleDouble sidecar files, or
several of these nested. `unpack` flattens whatever it is given into a list of MacFile objects.

StuffIt needs The Unarchiver's `unar` (a verified download on Windows, the system package
elsewhere); HFS volumes need the `machfs` Python package.
"""
import os
import struct
import subprocess
import tempfile
from dataclasses import dataclass, replace

from ..fetch_unar import ensure_unar

SEGMENT_HEADER = 100
SECTOR_SIZE = 2048
RAW_SECTOR_SIZE = 2352
RAW_SECTOR_SYNC = b"\0" + b"\xff" * 10 + b"\0"
RAW_SECTOR_MODE_AT = 15
RAW_SECTOR_DATA_AT = {1: 16, 2: 24}
MAX_NESTING = 8


@dataclass
class MacFile:
    path: str
    data: bytes
    rsrc: bytes
    type: bytes = b"????"
    creator: bytes = b"????"

    @property
    def name(self):
        return self.path.rsplit(":", 1)[-1]

    @property
    def is_pef(self):
        return self.data[:8] == b"Joy!peff"

    @property
    def has_code(self):
        from . import rsrc as rsrc_fmt
        if len(self.rsrc) < 16:
            return False
        try:
            return any(r.type == b"CODE" for r in rsrc_fmt.parse(self.rsrc))
        except Exception:
            return False

    @property
    def kind(self):
        """What the recompiler can do with this file: "ppc", "m68k" or ""."""
        if self.is_pef:
            return "ppc"
        if self.has_code:
            return "m68k"
        return ""


def apple_double_fork(data: bytes, entry_id: int = 2) -> bytes:
    """A fork out of an AppleDouble/AppleSingle wrapper (entry 1 = data, 2 = resource fork);
    data that is not wrapped is returned unchanged."""
    if len(data) >= 26 and data[:4] in (b"\x00\x05\x16\x07", b"\x00\x05\x16\x00"):
        count = struct.unpack(">H", data[24:26])[0]
        for i in range(count):
            o = 26 + i * 12
            eid, off, length = struct.unpack(">III", data[o:o + 12])
            if eid == entry_id:
                return data[off:off + length]
        return b""
    return data


def apple_double_finder_info(data: bytes):
    if len(data) >= 26 and data[:4] in (b"\x00\x05\x16\x07", b"\x00\x05\x16\x00"):
        info = apple_double_fork(data, 9)
        if len(info) >= 8:
            return info[:4], info[4:8]
    return b"????", b"????"


def is_diskcopy(image: bytes) -> bool:
    return len(image) > 84 and image[82:84] == b"\x01\x00" and image[0] < 64


def is_hfs(image: bytes) -> bool:
    """A raw HFS volume: its volume control block starts with the BD signature at byte 1024."""
    return len(image) >= 1026 and image[1024:1026] == b"BD"


def hfs_partition(image: bytes):
    """The HFS volume of a partitioned image (a CD-ROM or hard disk): the block 0 driver descriptor
    is followed by an Apple partition map, one entry per 512-byte block. None when there is none."""
    if image[:2] != b"ER" and image[512:514] != b"PM":
        return None
    for unit in (512, 2048):
        entry = unit
        while image[entry:entry + 2] == b"PM" and len(image) >= entry + 80:
            start, count = struct.unpack(">II", image[entry + 8:entry + 16])
            if image[entry + 48:entry + 80].split(b"\0")[0].lower() == b"apple_hfs":
                volume = image[start * unit:(start + count) * unit]
                if is_hfs(volume):
                    return volume
            entry += unit
    return None


def is_raw_cd(image: bytes) -> bool:
    return image[:12] == RAW_SECTOR_SYNC and len(image) >= RAW_SECTOR_SIZE


def cooked_sectors(image: bytes) -> bytes:
    """The data of a CD track that was copied with its sync, header and error correction bytes. An
    audio track after the data has no sync pattern and ends it."""
    out = []
    for at in range(0, len(image) - RAW_SECTOR_SIZE + 1, RAW_SECTOR_SIZE):
        data_at = RAW_SECTOR_DATA_AT.get(image[at + RAW_SECTOR_MODE_AT])
        if image[at:at + 12] != RAW_SECTOR_SYNC or data_at is None:
            break
        out.append(image[at + data_at:at + data_at + SECTOR_SIZE])
    return b"".join(out)


def disk_image_payload(image: bytes):
    """The HFS volume inside a disk image of any supported kind, or None for any other file."""
    if is_raw_cd(image):
        image = cooked_sectors(image)
    if is_hfs(image):
        return image
    if is_diskcopy(image):
        return diskcopy_payload(image)
    return hfs_partition(image)


def diskcopy_payload(image: bytes) -> bytes:
    """The raw disk contents of a DiskCopy 4.2 image."""
    if not is_diskcopy(image):
        raise ValueError("not a DiskCopy 4.2 image")
    data_size = struct.unpack(">I", image[64:68])[0]
    return image[84:84 + data_size]


def hfs_files(disk: bytes, prefix=""):
    """Every file of an HFS volume as MacFile objects."""
    import machfs
    vol = machfs.Volume()
    vol.read(disk)

    def walk(folder, where):
        for name, node in folder.items():
            path = f"{where}:{name}" if where else name
            if isinstance(node, machfs.File):
                yield MacFile(path, bytes(node.data), bytes(node.rsrc), bytes(node.type), bytes(node.creator))
            else:
                yield from walk(node, path)

    yield from walk(vol, prefix)


def unar_extract(archive: str, dest: str):
    """Unpack an archive with unar, keeping resource forks as AppleDouble '<name>.rsrc' files."""
    unar = ensure_unar()
    subprocess.run([unar, "-q", "-k", "visible", "-o", dest, archive], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _host_tree(root):
    """Files unar wrote: pair each data file with its '.rsrc' sidecar."""
    for dirpath, _, names in os.walk(root):
        names = set(names)
        rel = os.path.relpath(dirpath, root)
        where = "" if rel == "." else rel.replace(os.sep, ":")
        for name in sorted(names):
            if name.endswith(".rsrc") and name[:-5] in names:
                continue
            full = os.path.join(dirpath, name)
            base = name[:-5] if name.endswith(".rsrc") else name
            data = b""
            if not name.endswith(".rsrc"):
                with open(full, "rb") as f:
                    data = f.read()
            side = os.path.join(dirpath, base + ".rsrc")
            fork, ftype, creator = b"", b"????", b"????"
            if os.path.exists(side):
                with open(side, "rb") as f:
                    wrapped = f.read()
                fork = apple_double_fork(wrapped, 2)
                ftype, creator = apple_double_finder_info(wrapped)
            yield MacFile(f"{where}:{base}" if where else base, data, fork, ftype, creator)


def _join_stuffit_segments(files):
    """Replace a segmented StuffIt archive with what it holds. Installers that did not fit one floppy
    were split into files that each start with a 100-byte header: 0x21CF, the segment number (from 1)
    and the archive's name. The rest of every segment, in order, is one ordinary archive."""
    files = list(files)
    groups = {}
    for mf in files:
        if mf.data[:2] == b"\x21\xcf" and len(mf.data) > SEGMENT_HEADER:
            number, length = struct.unpack(">HB", mf.data[2:5])
            folder = mf.path.rpartition(":")[0]
            groups.setdefault((folder, mf.data[5:5 + length]), {})[number] = mf
    for (_, _title), parts in groups.items():
        first = parts.get(1)
        joined = b"".join(parts[n].data[SEGMENT_HEADER:] for n in sorted(parts))
        if first is None or sorted(parts) != list(range(1, len(parts) + 1)) or joined[:4] != b"SIT!" \
                or len(joined) < struct.unpack(">I", joined[6:10])[0]:
            continue
        with tempfile.TemporaryDirectory(prefix="centris-") as tmp:
            whole, dest = os.path.join(tmp, "joined.sit"), os.path.join(tmp, "out")
            with open(whole, "wb") as f:
                f.write(joined)
            try:
                unar_extract(whole, dest)
            except subprocess.CalledProcessError:
                continue
            inside = list(_host_tree(dest))
        folder = first.path + " contents"
        members = list(parts.values())
        files = [f for f in files if not any(f is m for m in members)]
        files += [MacFile(f"{folder}:{f.path}", f.data, f.rsrc, f.type, f.creator) for f in inside]
    return files


def is_archive(data: bytes) -> bool:
    return data[:4] == b"PK\3\4" or (data[:4] == b"SIT!" and data[10:14] == b"rLau") \
        or data[:16] == b"StuffIt (c)1997-" or data[:40] == b"(This file must be converted with BinHex"


def _archive_files(data: bytes):
    """What an archive found inside another container holds, or None when unar cannot read it."""
    with tempfile.TemporaryDirectory(prefix="centris-") as tmp:
        packed, dest = os.path.join(tmp, "nested"), os.path.join(tmp, "out")
        with open(packed, "wb") as f:
            f.write(data)
        try:
            unar_extract(packed, dest)
        except subprocess.CalledProcessError:
            return None
        return list(_host_tree(dest)) or None


def _files_inside(mf: MacFile):
    """The files of a disk image or archive, or None when `mf` is neither."""
    payload = disk_image_payload(mf.data)
    if payload is not None:
        try:
            return list(hfs_files(payload))
        except Exception:
            return None
    return _archive_files(mf.data) if is_archive(mf.data) else None


def _expand(files, nesting=0):
    """Replace every disk image and archive with its files, however deeply they are nested."""
    out = []
    for mf in _join_stuffit_segments(files):
        inside = _files_inside(mf) if nesting < MAX_NESTING else None
        if inside is None:
            out.append(mf)
        else:
            out += [replace(f, path=f"{mf.path}:{f.path}") for f in _expand(inside, nesting + 1)]
    return out


def unpack(path: str):
    """Flatten an archive, disk image or folder into MacFile objects, looking inside disk images
    and archives found along the way. A bare resource fork file is returned as a single MacFile."""
    if os.path.isdir(path):
        return _expand(_host_tree(path))
    if _looks_like_rsrc_fork(path):
        with open(path, "rb") as f:
            return [MacFile(os.path.basename(path), b"", f.read())]
    with open(path, "rb") as f:
        payload = disk_image_payload(f.read())
    if payload is not None:
        return _expand(hfs_files(payload))
    with tempfile.TemporaryDirectory(prefix="centris-") as tmp:
        unar_extract(path, tmp)
        return _expand(_host_tree(tmp))


def _looks_like_rsrc_fork(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        head = f.read(16)
    if len(head) < 16:
        return False
    data_off, map_off, data_len, map_len = struct.unpack(">IIII", head)
    return data_off == 256 and map_off == data_off + data_len and map_off + map_len == size


def find_app(files, app=None):
    """Pick the application to recompile: the one named by `app` (a full colon path or just the
    last part), or the only recompilable application when there is exactly one."""
    candidates = [f for f in files if f.kind]
    if app:
        want = app.lower()
        hits = [f for f in files if f.path.lower() == want or f.path.lower().endswith(":" + want)]
        hits = [f for f in hits if f.kind] or hits
        if not hits:
            raise LookupError(f"application {app!r} not found; recompilable files: "
                              + (", ".join(f.path for f in candidates) or "none"))
        return hits[0]
    apps = [f for f in candidates if f.type == b"APPL"] or candidates
    if len(apps) == 1:
        return apps[0]
    if not apps:
        raise LookupError("no 68k or PowerPC application found in the source")
    raise LookupError("several applications found; set [source] app to one of: " + ", ".join(f.path for f in apps))
