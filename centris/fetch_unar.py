"""Find The Unarchiver's command-line tools (unar/lsar).

StuffIt compression is only practically decodable with unar, so archive extraction uses it.
Windows downloads a cached copy verified against a SHA-256; other hosts use the system package.
"""
import hashlib
import io
import os
import shutil
import sys
import urllib.request
import zipfile

URL = "https://cdn.theunarchiver.com/downloads/unarWindows.zip"
SHA256 = "61a6b299606282f72f51c278801eac11d3dccfac83e2d68bccce33539912e0dd"
WINDOWS = os.name == "nt"


def cache_root():
    if WINDOWS:
        root = os.environ.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local")
        return os.path.join(root, "Centris")
    root = os.environ.get("XDG_CACHE_HOME", os.path.join(os.path.expanduser("~"), ".cache"))
    return os.path.join(root, "centris")


def cache_dir():
    return os.path.join(cache_root(), "unar")


DEST = cache_dir()


def unar_path():
    return os.path.join(DEST, "unar.exe")


def ensure_unar():
    if not WINDOWS:
        found = shutil.which("unar")
        if found:
            return found
        raise LookupError("unar not found: install The Unarchiver's unar package")
    if os.path.exists(unar_path()):
        return unar_path()
    print(f"fetching {URL}")
    req = urllib.request.Request(URL, headers={"User-Agent": "curl/8.0"})
    with urllib.request.urlopen(req) as resp:
        data = resp.read()
    digest = hashlib.sha256(data).hexdigest()
    if digest != SHA256:
        sys.exit(f"unar download checksum mismatch: {digest}")
    os.makedirs(DEST, exist_ok=True)
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name in z.namelist():
            if name.startswith("__MACOSX") or name.endswith("/"):
                continue
            with open(os.path.join(DEST, os.path.basename(name)), "wb") as f:
                f.write(z.read(name))
    return unar_path()


if __name__ == "__main__":
    print(ensure_unar())
