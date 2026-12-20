"""Getting a Macintosh application out of the container it was distributed in.

Classic Mac files have two forks (data and resource) plus a type and creator code, none of which
survive on other file systems, so programs come wrapped: StuffIt archives, DiskCopy floppy images
holding an HFS volume, AppleDouble sidecar files, or several of these nested. `unpack` flattens
whatever it is given into a list of MacFile objects.

StuffIt needs The Unarchiver's `unar` (a verified download on Windows, the system package
elsewhere); HFS volumes need the `machfs` Python package.
"""
import os
import struct
import subprocess
import tempfile
from dataclasses import dataclass

from ..fetch_unar import ensure_unar


@dataclass
class MacFile:
    path: str            # colon-separated, e.g. "Example App 1.0:Example App"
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


def unpack(path: str):
    """Flatten an archive, disk image or folder into MacFile objects, looking inside DiskCopy
    images found along the way. A bare resource fork file is returned as a single MacFile."""
    if os.path.isdir(path):
        files = list(_host_tree(path))
    else:
        with open(path, "rb") as f:
            head = f.read(1026)
        if is_diskcopy(head.ljust(85, b"\0")):
            with open(path, "rb") as f:
                return list(hfs_files(diskcopy_payload(f.read())))
        if is_hfs(head):
            with open(path, "rb") as f:
                return list(hfs_files(f.read()))
        if _looks_like_rsrc_fork(path):
            with open(path, "rb") as f:
                return [MacFile(os.path.basename(path), b"", f.read())]
        with tempfile.TemporaryDirectory(prefix="centris-") as tmp:
            unar_extract(path, tmp)
            files = list(_host_tree(tmp))
    out = []
    for mf in files:
        payload = None
        if is_diskcopy(mf.data):
            payload = diskcopy_payload(mf.data)
        elif is_hfs(mf.data):
            payload = mf.data
        if payload is not None:
            try:
                out.extend(hfs_files(payload, mf.path))
                continue
            except Exception:
                pass
        out.append(mf)
    return out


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
