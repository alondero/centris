"""The app's launcher icon made from the original's Finder icon, as Android resources.

Android 8 and later cut an icon to the shape the launcher likes, so they get a larger picture with the Mac icon
small enough to stay whole inside a circle. Older versions show the plain one.
"""
import os
import struct
import zlib

ICON_SIDE = 192
MASKED_SIDE = 432
BACKGROUND = "#DDDDDD"

ADAPTIVE_ICON = """<?xml version="1.0" encoding="utf-8"?>
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@color/icon_background" />
    <foreground android:drawable="@mipmap/icon_foreground" />
</adaptive-icon>
"""
COLOURS = f"""<?xml version="1.0" encoding="utf-8"?>
<resources>
    <color name="icon_background">{BACKGROUND}</color>
</resources>
"""


class IconError(Exception):
    pass


def png(side, rgba):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    rows = b"".join(b"\0" + rgba[at:at + side * 4] for at in range(0, len(rgba), side * 4))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def enlarged(image, side):
    """The icon in the middle of a transparent square, each pixel as the same number of whole pixels."""
    factor = ICON_SIDE // max(image.width, image.height)
    left, top = (side - image.width * factor) // 2, (side - image.height * factor) // 2
    out = bytearray(side * side * 4)
    for y in range(image.height):
        pixels = [image.rgba[at:at + 4] for at in range(y * image.width * 4, (y + 1) * image.width * 4, 4)]
        row = b"".join(pixel * factor for pixel in pixels)
        for line in range(top + y * factor, top + (y + 1) * factor):
            at = (line * side + left) * 4
            out[at:at + len(row)] = row
    return bytes(out)


def write_resources(images, folder):
    """Write the app icon made from an application's icons, sorted by size, into a resource folder."""
    fitting = [i for i in images if max(i.width, i.height) <= ICON_SIDE]
    if not fitting:
        raise IconError("the original has no icon to use")
    files = {
        "mipmap-xxxhdpi/icon.png": png(ICON_SIDE, enlarged(fitting[-1], ICON_SIDE)),
        "mipmap-xxxhdpi/icon_foreground.png": png(MASKED_SIDE, enlarged(fitting[-1], MASKED_SIDE)),
        "mipmap-anydpi-v26/icon.xml": ADAPTIVE_ICON.encode(),
        "values/icon.xml": COLOURS.encode(),
    }
    for name, content in files.items():
        path = os.path.join(folder, *name.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(content)
