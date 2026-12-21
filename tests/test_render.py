"""Tests of the golden-screenshot runner: images, comparison, suite loading and an end-to-end run."""
import os
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import render  # noqa: E402
from centris.build import BuildError, find_gcc  # noqa: E402
from centris.render import Image, compare_images, read_bmp, read_png, write_diff, write_png  # noqa: E402

FAKE_RENDERER = r"""
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *script = NULL;
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--script")) script = argv[i + 1];
    if (!script) return 2;
    FILE *f = fopen(script, "r");
    if (!f) return 3;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char path[900];
        if (sscanf(line, "screenshot %899s", path) == 1) {
            unsigned char row[12] = {0, 0, 255, 0, 255, 0, 255, 0, 0, 0, 0, 0};
            unsigned char header[54] = {'B','M'};
            unsigned int size = 54 + sizeof row * 2;
            header[2] = (unsigned char)size; header[3] = (unsigned char)(size >> 8);
            header[10] = 54;
            header[14] = 40;
            header[18] = 3;
            header[22] = 2;
            header[26] = 1;
            header[28] = 24;
            header[34] = sizeof row * 2;
            FILE *out = fopen(path, "wb");
            if (!out) return 4;
            fwrite(header, 1, sizeof header, out);
            fwrite(row, 1, sizeof row, out);
            fwrite(row, 1, sizeof row, out);
            fclose(out);
        }
    }
    fclose(f);
    return 0;
}
"""


def bmp_bytes(width, height, pixels_top_down, bpp=24):
    """Build a bottom-up BMP for tests. pixels_top_down is [(r,g,b)] rows."""
    step = bpp // 8
    stride = (width * step + 3) & ~3
    rows = []
    for y in range(height - 1, -1, -1):
        row = bytearray(stride)
        for x in range(width):
            r, g, b = pixels_top_down[y][x]
            row[x * step:x * step + 3] = bytes((b, g, r))
        rows.append(bytes(row))
    body = b"".join(rows)
    header = bytearray(54)
    header[0:2] = b"BM"
    struct.pack_into("<I", header, 2, 54 + len(body))
    struct.pack_into("<I", header, 10, 54)
    struct.pack_into("<I", header, 14, 40)
    struct.pack_into("<ii", header, 18, width, height)
    struct.pack_into("<HH", header, 26, 1, bpp)
    struct.pack_into("<I", header, 30, 0)
    struct.pack_into("<I", header, 34, len(body))
    return bytes(header) + body


def make_image(width, height, base=(0, 0, 0), changes=None):
    px = bytearray(width * height * 3)
    for i in range(width * height):
        px[i * 3:i * 3 + 3] = bytes(base)
    for x, y, rgb in changes or []:
        i = (y * width + x) * 3
        px[i:i + 3] = bytes(rgb)
    return Image(width, height, bytes(px))


def png_with_filter(path, image, kind):
    stride = image.width * 3
    rows = [image.rgb[y * stride:(y + 1) * stride] for y in range(image.height)]
    raw = bytearray()
    prev = bytes(stride)
    for line in rows:
        raw.append(kind)
        for i in range(stride):
            left = line[i - 3] if i >= 3 else 0
            up = prev[i]
            upper_left = prev[i - 3] if i >= 3 else 0
            if kind == 1:
                value = line[i] - left
            elif kind == 2:
                value = line[i] - up
            elif kind == 3:
                value = line[i] - ((left + up) >> 1)
            elif kind == 4:
                p = left + up - upper_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upper_left)
                pred = left if (pa <= pb and pa <= pc) else (up if pb <= pc else upper_left)
                value = line[i] - pred
            else:
                value = line[i]
            raw.append(value & 0xFF)
        prev = line
    import zlib
    def chunk(tag, payload):
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
    data = b"\x89PNG\r\n\x1a\n"
    data += chunk(b"IHDR", struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0))
    data += chunk(b"IDAT", zlib.compress(bytes(raw)))
    data += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)


def make_project(tmp, files=None):
    with open(os.path.join(tmp, "game.toml"), "w", encoding="utf-8") as f:
        f.write('[game]\nname = "Fake"\nexe = "fake"\n')
    for rel, text in (files or {}).items():
        path = os.path.join(tmp, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    return tmp


class ImageTest(unittest.TestCase):
    def test_bmp_24_and_32_bit_read(self):
        pixels = [[(255, 0, 0), (0, 255, 0), (0, 0, 255)], [(1, 2, 3), (4, 5, 6), (7, 8, 9)]]
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "a.bmp")
            with open(path, "wb") as f:
                f.write(bmp_bytes(3, 2, pixels))
            image = read_bmp(path)
            self.assertEqual((image.width, image.height), (3, 2))
            self.assertEqual(image.rgb, make_image(3, 2, changes=[(x, y, rgb) for y in range(2) for x, rgb in enumerate(pixels[y])]).rgb)
            with open(path, "wb") as f:
                f.write(bmp_bytes(3, 2, pixels, bpp=32))
            image32 = read_bmp(path)
            self.assertEqual(image32.rgb, image.rgb)
            with self.assertRaises(render.RenderError):
                read_bmp(os.path.join(tmp, "missing.bmp"))

    def test_png_roundtrip_and_all_filters(self):
        image = make_image(5, 4, base=(10, 20, 30), changes=[(1, 1, (255, 0, 0)), (4, 0, (0, 128, 255)), (2, 3, (9, 8, 7))])
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "a.png")
            write_png(path, image)
            self.assertEqual(read_png(path).rgb, image.rgb)
            for kind in range(5):
                png_with_filter(path, image, kind)
                self.assertEqual(read_png(path).rgb, image.rgb, f"filter {kind}")
            with open(path, "wb") as f:
                f.write(b"not a png")
            with self.assertRaises(render.RenderError):
                read_png(path)
            bad_ihdr = (b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 2) + b"IHDR"
                        + b"\x00\x01" + struct.pack(">I", 0))
            with open(path, "wb") as f:
                f.write(bad_ihdr)
            with self.assertRaises(render.RenderError):
                read_png(path)

    def test_compare_exact_tolerance_and_ignore(self):
        expected = make_image(6, 4, base=(10, 10, 10))
        actual = make_image(6, 4, base=(10, 10, 10), changes=[(1, 1, (20, 10, 10)), (4, 2, (255, 10, 10))])
        diff = compare_images(actual, expected)
        self.assertEqual(diff["pixels"], 2)
        self.assertEqual(diff["bbox"], (1, 1, 5, 3))
        self.assertEqual(diff["first"], (1, 1, (20, 10, 10), (10, 10, 10)))
        self.assertEqual(diff["max_delta"], 245)
        self.assertEqual(compare_images(expected, expected), None)
        # per-channel delta tolerance treats the small change as equal; the large one remains
        diff = compare_images(actual, expected, max_delta=10)
        self.assertEqual(diff["pixels"], 1)
        self.assertEqual(diff["first"][0], 4)
        # pixel-count tolerance accepts one differing pixel
        self.assertIsNone(compare_images(actual, expected, max_delta=10, tolerance=1))
        # ignore rectangles mask both differing pixels
        diff = compare_images(actual, expected, ignore=[[0, 0, 2, 2], [3, 1, 6, 3]])
        self.assertIsNone(diff)
        self.assertEqual(compare_images(expected, make_image(5, 4))["size"], (6, 4, 5, 4))

    def test_diff_image_highlights_changed_pixels(self):
        expected = make_image(4, 2, base=(100, 100, 100))
        actual = make_image(4, 2, base=(100, 100, 100), changes=[(2, 1, (200, 0, 0))])
        diff = compare_images(actual, expected)
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "diff.png")
            write_diff(path, actual, diff)
            out = read_png(path)
        at = (1 * 4 + 2) * 3
        self.assertEqual(out.rgb[at:at + 3], b"\xff\x00\x00")
        other = 0
        self.assertEqual(out.rgb[other:other + 3], bytes([64 + (100 // 2)] * 3))

    def test_diff_with_ignore_rectangle_keeps_pixel_alignment(self):
        expected = make_image(6, 2, base=(100, 100, 100))
        actual = make_image(6, 2, base=(100, 100, 100),
                            changes=[(2, 0, (200, 0, 0)), (4, 0, (0, 200, 0))])
        diff = compare_images(actual, expected, ignore=[[1, 0, 4, 1]])
        self.assertIsNotNone(diff)
        self.assertEqual(diff["pixels"], 1)
        self.assertEqual(diff["bbox"], (4, 0, 5, 1))
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "diff.png")
            write_diff(path, actual, diff)
            out = read_png(path)

        def pixel(image, x, y):
            i = (y * image.width + x) * 3
            return image.rgb[i:i + 3]

        self.assertEqual(pixel(out, 4, 0), b"\xff\x00\x00")
        self.assertNotEqual(pixel(out, 2, 0), b"\xff\x00\x00")
        self.assertNotEqual(pixel(out, 0, 0), b"\xff\x00\x00")


class SuiteTest(unittest.TestCase):
    def test_loads_scripts_with_defaults_and_overrides(self):
        with tempfile.TemporaryDirectory() as tmp:
            make_project(tmp, {
                "tests/render/b.txt": "quit\n",
                "tests/render/a.txt": "quit\n",
                "tests/render.toml": (
                    "[defaults]\n"
                    "tolerance = 5\n"
                    "[scenes.a]\n"
                    "ignore = [[0, 0, 10, 20]]\n"
                    "timeout = 30\n"
                    "extra_args = [\"--screen\", \"640x480\"]\n"
                ),
            })
            from centris import config
            scenes = render.load_suite(config.load(tmp))
            self.assertEqual([s.name for s in scenes], ["a", "b"])
            a, b = scenes
            self.assertEqual(a.script, os.path.join("tests", "render", "a.txt"))
            self.assertEqual(a.ignore, [[0, 0, 10, 20]])
            self.assertEqual(a.tolerance, 5)
            self.assertEqual(a.timeout, 30)
            self.assertEqual(a.extra_args, ["--screen", "640x480"])
            self.assertEqual((b.ignore, b.tolerance, b.timeout), ([], 5, 120.0))

    def test_bad_suite_files_are_reported(self):
        cases = {
            "no scripts": ({}, None),
            "unknown key": ({"tests/render.toml": "[defaults]\ntolerence = 2\n"}, "tolerence"),
            "bad ignore": ({"tests/render/a.txt": "quit\n",
                            "tests/render.toml": "[scenes.a]\nignore = [1, 2]\n"}, "ignore"),
            "missing script": ({"tests/render.toml": "[scenes.ghost]\ntolerance = 2\n"}, "ghost"),
            "scene with space": ({"tests/render/bad name.txt": "quit\n"}, "whitespace"),
        }
        for label, (files, needle) in cases.items():
            with self.subTest(label=label), tempfile.TemporaryDirectory() as tmp:
                make_project(tmp, files)
                from centris import config
                with self.assertRaises(render.RenderError) as cm:
                    render.load_suite(config.load(tmp))
                if needle:
                    self.assertIn(needle, str(cm.exception))


class EndToEndTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.gcc = find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e

    def test_run_project_update_check_fail_and_ignore(self):
        with tempfile.TemporaryDirectory() as tmp:
            make_project(tmp, {
                "tests/render/demo.txt": "screenshot {out}/green.bmp\nscreenshot {out}/other.bmp\n",
            })
            src = os.path.join(tmp, "fake.c")
            with open(src, "w", encoding="utf-8") as f:
                f.write(FAKE_RENDERER)
            exe = os.path.join(tmp, "fake" + (".exe" if os.name == "nt" else ""))
            built = subprocess.run([self.gcc, src, "-o", exe], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            logs = []
            result = render.run_project(tmp, update=True, build=False, log=logs.append)
            self.assertEqual(result.status, "update", logs)
            golden = os.path.join(tmp, "tests", "render", "golden", "demo", "green.png")
            self.assertTrue(os.path.exists(golden))
            self.assertTrue(any(line.startswith("WROTE") for line in logs), logs)
            image = read_png(golden)
            self.assertEqual((image.width, image.height), (3, 2))

            logs.clear()
            result = render.run_project(tmp, build=False, log=logs.append)
            self.assertEqual(result.status, "pass", logs)
            self.assertEqual(len(result.shots), 2)

            # changing one golden pixel fails with details and writes a diff image
            rgb = bytearray(read_png(golden).rgb)
            rgb[(1 * 3 + 1) * 3:(1 * 3 + 1) * 3 + 3] = b"\x00\x00\x00"
            write_png(golden, Image(3, 2, bytes(rgb)))
            logs.clear()
            result = render.run_project(tmp, build=False, log=logs.append)
            self.assertEqual(result.status, "fail")
            shot = next(s for s in result.shots if s.name == "green.bmp")
            self.assertEqual(shot.status, "fail")
            self.assertIn("1 of 6 pixels differ", shot.detail)
            self.assertTrue(os.path.exists(shot.diff))
            self.assertTrue(any("FAIL" in line for line in logs))

            # an ignore rectangle accepts the mismatch
            with open(os.path.join(tmp, "tests", "render.toml"), "w", encoding="utf-8") as f:
                f.write("[scenes.demo]\nignore = [[0, 0, 3, 2]]\n")
            result = render.run_project(tmp, build=False, log=lambda *_: None)
            self.assertEqual(result.status, "pass")

            # an orphan golden (no captured screenshot) fails instead of being ignored
            orphan = os.path.join(tmp, "tests", "render", "golden", "demo", "ghost.png")
            write_png(orphan, Image(1, 1, b"\x00\x00\x00"))
            result = render.run_project(tmp, build=False, log=lambda *_: None)
            self.assertEqual(result.status, "fail")
            self.assertTrue(any("no matching screenshot" in s.detail for s in result.shots))
            os.remove(orphan)
            self.assertEqual(render.run_project(tmp, build=False, log=lambda *_: None).status, "pass")

            # --only selects scenes and reports typos
            result = render.run_project(tmp, only=["demo"], build=False, log=lambda *_: None)
            self.assertEqual(result.status, "pass")
            with self.assertRaises(render.RenderError) as cm:
                render.run_project(tmp, only=["ghost"], build=False, log=lambda *_: None)
            self.assertIn("ghost", str(cm.exception))

    def test_platform_golden_is_preferred(self):
        with tempfile.TemporaryDirectory() as tmp:
            make_project(tmp, {"tests/render/a.txt": "screenshot {out}/one.bmp\n"})
            src = os.path.join(tmp, "fake.c")
            with open(src, "w", encoding="utf-8") as f:
                f.write(FAKE_RENDERER)
            exe = os.path.join(tmp, "fake" + (".exe" if os.name == "nt" else ""))
            built = subprocess.run([self.gcc, src, "-o", exe], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            render.run_project(tmp, update=True, build=False, platform=True, log=lambda *_: None)
            specific = os.path.join(tmp, "tests", "render", "golden", "a", f"one.{sys.platform}.png")
            self.assertTrue(os.path.exists(specific))
            self.assertFalse(os.path.exists(os.path.join(tmp, "tests", "render", "golden", "a", "one.png")))
            result = render.run_project(tmp, build=False, log=lambda *_: None)
            self.assertEqual(result.status, "pass")


if __name__ == "__main__":
    unittest.main()
