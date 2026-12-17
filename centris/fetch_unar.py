"""Download The Unarchiver's command-line tools (unar/lsar) for Windows.

StuffIt compression is only practically decodable with unar, so archive extraction uses it.
The download is cached in tools/unar and verified against a SHA-256.
"""
import hashlib
import io
import os
import sys
import urllib.request
import zipfile

URL = "https://cdn.theunarchiver.com/downloads/unarWindows.zip"
SHA256 = "61a6b299606282f72f51c278801eac11d3dccfac83e2d68bccce33539912e0dd"
DEST = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "unar")


def unar_path():
    return os.path.join(DEST, "unar.exe")


def ensure_unar():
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
