"""Golden-screenshot regression scenes for a Centris project.

A project opts in with scripts under tests/render/*.txt. A script is an ordinary
headless script; the token {out} expands to build/render/<scene>, where screenshots are written:

    wait 1200
    cmd n
    wait 600
    screenshot {out}/game.bmp
    quit

Each produced screenshot build/render/<scene>/game.bmp is compared with
tests/render/golden/<scene>/game.png. Optional tests/render.toml tunes comparison per scene:

    [defaults]
    tolerance = 0              # differing pixels allowed outside ignored rectangles
    max_delta = 0              # per-channel delta treated as identical (0 = exact)

    [scenes.title]
    ignore = [[0, 0, 640, 20]] # rectangles not compared: left, top, right, bottom
    tolerance = 40
    max_delta = 2
    timeout = 60
    extra_args = ["--screen", "640x480"]

Run: python -m centris render <project> [<project> ...] [--update] [--only SCENE ...]
"""
import binascii
import os
import shutil
import struct
import subprocess
import sys
import time
import tomllib
import zlib
from dataclasses import dataclass, field

from . import build as build_mod
from . import config, extract


class RenderError(Exception):
    pass


@dataclass
class Image:
    width: int
    height: int
    rgb: bytes


@dataclass
class Scene:
    name: str
    script: str
    ignore: list = field(default_factory=list)
    tolerance: int = 0
    max_delta: int = 0
    timeout: float = 120.0
    extra_args: list = field(default_factory=list)


@dataclass
class ShotResult:
    name: str
    status: str                 # "pass", "fail" or "update"
    actual: str
    golden: str
    detail: str = ""
    diff: str = ""
    duration: float = 0.0


@dataclass
class SceneResult:
    name: str
    status: str                 # "pass", "fail" or "update"
    detail: str = ""
    shots: list = field(default_factory=list)
    duration: float = 0.0


@dataclass
class ProjectResult:
    project: str
    name: str
    status: str                 # "pass", "fail", "update" or "skip"
    detail: str = ""
    build_seconds: float = 0.0
    scenes: list = field(default_factory=list)

    @property
    def shots(self):
        return [s for scene in self.scenes for s in scene.shots]


# ---- images (24/32-bit BMP written by the runtime, RGB PNG goldens) ----------------------------

def read_bmp(path):
    """Read an uncompressed 24- or 32-bit BMP into top-down RGB bytes."""
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError as e:
        raise RenderError(f"{path}: {e}") from e
    if len(data) < 54 or data[:2] != b"BM":
        raise RenderError(f"{path}: not a BMP file")
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    planes, bpp = struct.unpack_from("<HH", data, 26)
    compression = struct.unpack_from("<I", data, 30)[0]
    if planes != 1 or bpp not in (24, 32) or compression != 0:
        raise RenderError(f"{path}: unsupported BMP (bpp={bpp}, compression={compression})")
    if width <= 0 or height == 0:
        raise RenderError(f"{path}: invalid BMP size {width}x{height}")
    bottom_up = height > 0
    height = abs(height)
    step = bpp // 8
    stride = (width * step + 3) & ~3
    if len(data) < offset + stride * height:
        raise RenderError(f"{path}: truncated BMP")
    out = bytearray(width * height * 3)
    for y in range(height):
        src_y = height - 1 - y if bottom_up else y
        row = data[offset + src_y * stride:offset + src_y * stride + width * step]
        dst = y * width * 3
        out[dst:dst + width * 3:3] = row[2::step]
        out[dst + 1:dst + width * 3:3] = row[1::step]
        out[dst + 2:dst + width * 3:3] = row[0::step]
    return Image(width, height, bytes(out))


def _png_chunk(tag, payload):
    return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", binascii.crc32(tag + payload) & 0xFFFFFFFF)


def write_png(path, image):
    """Write top-down RGB pixels as an 8-bit RGB PNG."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    stride = image.width * 3
    raw = b"".join(b"\x00" + image.rgb[y * stride:(y + 1) * stride] for y in range(image.height))
    data = b"\x89PNG\r\n\x1a\n"
    data += _png_chunk(b"IHDR", struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0))
    data += _png_chunk(b"IDAT", zlib.compress(raw, 9))
    data += _png_chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def read_png(path):
    """Read an 8-bit RGB or RGBA non-interlaced PNG into top-down RGB bytes."""
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError as e:
        raise RenderError(f"{path}: {e}") from e
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise RenderError(f"{path}: not a PNG file")
    pos = 8
    width = height = color_type = None
    idat = []
    while pos + 8 <= len(data):
        length, tag = struct.unpack_from(">I4s", data, pos)
        if pos + 12 + length > len(data):
            raise RenderError(f"{path}: truncated PNG chunk {tag!r}")
        payload = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            if len(payload) != 13:
                raise RenderError(f"{path}: malformed PNG header")
            width, height, depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", payload)
            if depth != 8 or color_type not in (2, 6) or interlace != 0:
                raise RenderError(f"{path}: need a non-interlaced 8-bit RGB/RGBA PNG")
        elif tag == b"IDAT":
            idat.append(payload)
        elif tag == b"IEND":
            break
    if width is None:
        raise RenderError(f"{path}: missing PNG header")
    channels = 4 if color_type == 6 else 3
    stride = width * channels
    try:
        raw = zlib.decompress(b"".join(idat))
    except zlib.error as e:
        raise RenderError(f"{path}: bad PNG data: {e}") from e
    if len(raw) < (stride + 1) * height:
        raise RenderError(f"{path}: truncated PNG data")
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        base = y * (stride + 1)
        kind = raw[base]
        line = bytearray(raw[base + 1:base + 1 + stride])
        if kind == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif kind == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif kind == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                upper = previous[i]
                upper_left = previous[i - channels] if i >= channels else 0
                line[i] = (line[i] + _paeth(left, upper, upper_left)) & 0xFF
        elif kind != 0:
            raise RenderError(f"{path}: unknown PNG row filter {kind}")
        rows.append(bytes(line))
        previous = line
    if color_type == 2:
        return Image(width, height, b"".join(rows))
    out = bytearray(width * height * 3)
    for y, line in enumerate(rows):
        dst = y * width * 3
        for x in range(width):
            r, g, b = line[x * 4:x * 4 + 3]
            out[dst + x * 3:dst + x * 3 + 3] = bytes((r, g, b))
    return Image(width, height, bytes(out))


def _ignored_rows(ignore, width, height):
    rows = {}
    for rect in ignore:
        if len(rect) != 4:
            raise RenderError(f"ignore rectangle must be [left, top, right, bottom]: {rect!r}")
        x0, y0, x1, y1 = (int(v) for v in rect)
        x0, x1 = sorted((x0, x1))
        y0, y1 = sorted((y0, y1))
        x0, x1 = max(0, min(x0, width)), max(0, min(x1, width))
        y0, y1 = max(0, min(y0, height)), max(0, min(y1, height))
        if x0 >= x1 or y0 >= y1:
            continue
        for y in range(y0, y1):
            rows.setdefault(y, []).append((x0, x1))
    return {y: sorted(spans) for y, spans in rows.items()}


def _in_spans(x, spans):
    for start, end in spans:
        if x < start:
            return False
        if x < end:
            return True
    return False


def compare_images(actual, expected, ignore=(), tolerance=0, max_delta=0):
    """Return None when the images match within the limits, else a dict describing the difference."""
    if (actual.width, actual.height) != (expected.width, expected.height):
        return {"size": (actual.width, actual.height, expected.width, expected.height)}
    if actual.rgb == expected.rgb:
        return None
    width, height = actual.width, expected.height
    rows = _ignored_rows(ignore, width, height)
    a, b = actual.rgb, expected.rgb
    differing = 0
    worst = 0
    bbox = None
    first = None
    changed_rows = {}
    for y in range(height):
        spans = rows.get(y)
        arow = y * width * 3
        changed = bytearray(width)
        for x in range(width):
            if spans and _in_spans(x, spans):
                continue
            i = arow + x * 3
            ar, ag, ab = a[i], a[i + 1], a[i + 2]
            er, eg, eb = b[i], b[i + 1], b[i + 2]
            delta = max(abs(ar - er), abs(ag - eg), abs(ab - eb))
            if delta > max_delta:
                differing += 1
                if delta > worst:
                    worst = delta
                if bbox is None:
                    bbox = [x, y, x + 1, y + 1]
                else:
                    if x < bbox[0]:
                        bbox[0] = x
                    if y < bbox[1]:
                        bbox[1] = y
                    if x + 1 > bbox[2]:
                        bbox[2] = x + 1
                    if y + 1 > bbox[3]:
                        bbox[3] = y + 1
                if first is None:
                    first = (x, y, (ar, ag, ab), (er, eg, eb))
                changed[x] = 1
        changed_rows[y] = changed
    if differing <= tolerance:
        return None
    return {
        "pixels": differing,
        "total": width * height,
        "max_delta": worst,
        "bbox": tuple(bbox) if bbox else None,
        "first": first,
        "changed_rows": changed_rows,
    }


def write_diff(path, actual, difference):
    """Write the actual image dimmed, with differing pixels highlighted in red."""
    width, height = actual.width, actual.height
    changed_rows = difference.get("changed_rows", {})
    out = bytearray(actual.rgb)
    for y in range(height):
        changed = changed_rows.get(y)
        if not changed:
            continue
        row = y * width * 3
        rowbytes = bytes(out[row:row + width * 3])
        buf = bytearray(width * 3)
        for x in range(width):
            r, g, b = rowbytes[x * 3:x * 3 + 3]
            if changed[x]:
                buf[x * 3:x * 3 + 3] = b"\xff\x00\x00"
            else:
                grey = (r * 30 + g * 59 + b * 11) // 100
                grey = grey // 2 + 64
                buf[x * 3:x * 3 + 3] = bytes((grey, grey, grey))
        out[row:row + width * 3] = buf
    write_png(path, Image(width, height, bytes(out)))


# ---- suite loading ---------------------------------------------------------------------------

SUITE_KEYS = {"ignore", "tolerance", "max_delta", "timeout", "extra_args", "script"}


def _scene_options(table, where):
    unknown = sorted(set(table) - SUITE_KEYS)
    if unknown:
        raise RenderError(f"{where}: unknown key(s) {', '.join(unknown)} (allowed: {', '.join(sorted(SUITE_KEYS))})")
    out = {}
    if "ignore" in table:
        rects = table["ignore"]
        if not isinstance(rects, list):
            raise RenderError(f"{where}: ignore must be a list of [left, top, right, bottom] rectangles")
        for rect in rects:
            if (not isinstance(rect, list) or len(rect) != 4
                    or not all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in rect)):
                raise RenderError(f"{where}: ignore rectangle must be [left, top, right, bottom]: {rect!r}")
        out["ignore"] = [[int(v) for v in rect] for rect in rects]
    for key in ("tolerance", "max_delta", "timeout"):
        if key in table:
            value = table[key]
            if isinstance(value, bool) or not isinstance(value, (int, float)) or value < 0:
                raise RenderError(f"{where}: {key} must be a non-negative number")
            out[key] = value
    if "extra_args" in table:
        if not isinstance(table["extra_args"], list) or not all(isinstance(v, str) for v in table["extra_args"]):
            raise RenderError(f"{where}: extra_args must be a list of strings")
        out["extra_args"] = list(table["extra_args"])
    if "script" in table:
        if not isinstance(table["script"], str):
            raise RenderError(f"{where}: script must be a path string")
        out["script"] = table["script"]
    return out


def load_suite(game):
    """Load scene scripts and their tests/render.toml overrides for a project."""
    render_dir = game.path(os.path.join("tests", "render"))
    scripts = {}
    if os.path.isdir(render_dir):
        for name in sorted(os.listdir(render_dir)):
            path = os.path.join(render_dir, name)
            if os.path.isfile(path) and name.endswith(".txt"):
                scripts[name[:-4]] = os.path.relpath(path, game.dir)
    defaults = {}
    configured = {}
    cfg_path = game.path(os.path.join("tests", "render.toml"))
    if os.path.exists(cfg_path):
        try:
            with open(cfg_path, "rb") as f:
                raw = tomllib.load(f)
        except (OSError, tomllib.TOMLDecodeError) as e:
            raise RenderError(f"{cfg_path}: {e}") from e
        unknown_top = sorted(set(raw) - {"defaults", "scenes"})
        if unknown_top:
            raise RenderError(f"{cfg_path}: unknown section(s) {', '.join(unknown_top)} (allowed: defaults, scenes)")
        if "defaults" in raw:
            if not isinstance(raw["defaults"], dict):
                raise RenderError(f"{cfg_path}: [defaults] must be a table")
            defaults = _scene_options(raw["defaults"], f"{cfg_path} [defaults]")
        scenes_table = raw.get("scenes", {})
        if not isinstance(scenes_table, dict):
            raise RenderError(f"{cfg_path}: [scenes] must be a table")
        for name, table in scenes_table.items():
            if not isinstance(table, dict):
                raise RenderError(f"{cfg_path}: [scenes.{name}] must be a table")
            configured[name] = _scene_options(table, f"{cfg_path} [scenes.{name}]")
            if "script" in configured[name]:
                path = game.path(configured[name]["script"])
                if not os.path.isfile(path):
                    raise RenderError(f"{cfg_path}: [scenes.{name}] script not found: {path}")
                scripts[name] = configured[name]["script"]
            elif name not in scripts:
                raise RenderError(f"{cfg_path}: [scenes.{name}] has no matching tests/render/{name}.txt and no script key")
    if not scripts:
        raise RenderError(f"{game.dir}: no scene scripts under tests/render (expected tests/render/*.txt)")
    scenes = []
    for name in sorted(scripts):
        if not name or any(ch.isspace() for ch in name):
            raise RenderError(f"{game.dir}: scene name {name!r} must not contain whitespace")
        opts = dict(defaults)
        opts.update(configured.get(name, {}))
        scenes.append(Scene(
            name=name,
            script=scripts[name],
            ignore=opts.get("ignore", []),
            tolerance=int(opts.get("tolerance", 0)),
            max_delta=int(opts.get("max_delta", 0)),
            timeout=float(opts.get("timeout", 120.0)),
            extra_args=list(opts.get("extra_args", [])),
        ))
    return scenes


# ---- running ---------------------------------------------------------------------------------

def _tail(text, limit=1600):
    text = text.strip()
    if len(text) <= limit:
        return text
    return "..." + text[-limit:]


def _golden_path(game, scene_name, shot_rel, platform):
    base = os.path.join(game.dir, "tests", "render", "golden", scene_name, os.path.splitext(shot_rel)[0])
    if platform:
        return f"{base}.{sys.platform}.png"
    specific = f"{base}.{sys.platform}.png"
    if os.path.exists(specific):
        return specific
    return base + ".png"


def _compare_shot(game, scene, shot_rel, bmp_path, out_dir, update, platform):
    golden_path = _golden_path(game, scene.name, shot_rel, platform)
    shown = os.path.relpath(golden_path, game.dir)
    shot = ShotResult(name=shot_rel, status="pass", actual=bmp_path, golden=golden_path)
    try:
        actual = read_bmp(bmp_path)
    except RenderError as e:
        shot.status, shot.detail = "fail", str(e)
        return shot
    if update:
        try:
            write_png(golden_path, actual)
        except OSError as e:
            shot.status, shot.detail = "fail", f"cannot write golden {golden_path}: {e}"
            return shot
        shot.status, shot.detail = "update", f"wrote {shown}"
        return shot
    if not os.path.exists(golden_path):
        shot.status, shot.detail = "fail", f"missing golden {shown} (run with --update to create it)"
        return shot
    try:
        expected = read_png(golden_path)
    except RenderError as e:
        shot.status, shot.detail = "fail", str(e)
        return shot
    difference = compare_images(actual, expected, scene.ignore, scene.tolerance, scene.max_delta)
    if difference is None:
        return shot
    shot.status = "fail"
    if "size" in difference:
        aw, ah, ew, eh = difference["size"]
        shot.detail = f"size differs: actual {aw}x{ah}, golden {ew}x{eh}"
        return shot
    diff_path = os.path.join(out_dir, os.path.splitext(shot_rel)[0] + ".diff.png")
    try:
        write_diff(diff_path, actual, difference)
        shot.diff = diff_path
    except OSError:
        pass
    details = [f"{difference['pixels']} of {difference['total']} pixels differ"
               + (f" (max channel delta {difference['max_delta']})" if difference["max_delta"] else ""),
               f"golden {shown}"]
    if difference.get("bbox"):
        details.append("bbox " + "x".join(str(v) for v in difference["bbox"]))
    if difference.get("first"):
        x, y, was, want = difference["first"]
        details.append(f"first at ({x},{y}): actual {was[0]:02X}{was[1]:02X}{was[2]:02X}, golden {want[0]:02X}{want[1]:02X}{want[2]:02X}")
    if shot.diff:
        details.append(f"diff {os.path.relpath(diff_path, game.dir)}")
    shot.detail = "; ".join(details)
    return shot


def _run_scene(game, scene, update, platform):
    started = time.time()
    out_dir = os.path.join(game.build_dir, "render", scene.name)
    shutil.rmtree(out_dir, ignore_errors=True)
    os.makedirs(out_dir, exist_ok=True)
    data_dir = os.path.join(out_dir, "data")
    extract.copy_data_files(game, data_dir)
    script_src = game.path(scene.script)
    try:
        with open(script_src, encoding="utf-8") as f:
            text = f.read()
    except OSError as e:
        return SceneResult(scene.name, "fail", f"cannot read script {scene.script}: {e}")
    out_token = os.path.relpath(out_dir, game.dir).replace(os.sep, "/")
    script_path = os.path.join(out_dir, "script.txt")
    with open(script_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text.replace("{out}", out_token))
    args = [game.exe_path, "--headless", "--script", os.path.abspath(script_path),
            "--data-dir", os.path.abspath(data_dir), *scene.extra_args]
    try:
        proc = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace",
                              timeout=scene.timeout, cwd=game.dir)
    except subprocess.TimeoutExpired:
        return SceneResult(scene.name, "fail", f"timed out after {scene.timeout:g}s", duration=time.time() - started)
    except OSError as e:
        return SceneResult(scene.name, "fail", f"cannot run {game.exe_path}: {e}", duration=time.time() - started)
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    if proc.returncode != 0 or "FATAL" in combined:
        detail = f"exit code {proc.returncode}"
        tail = _tail(proc.stderr or proc.stdout or "")
        if tail:
            detail += "\n" + tail
        return SceneResult(scene.name, "fail", detail, duration=time.time() - started)
    shots = []
    for dirpath, dirnames, filenames in os.walk(out_dir):
        dirnames[:] = sorted(d for d in dirnames if d != "data")
        for filename in sorted(filenames):
            if not filename.lower().endswith(".bmp"):
                continue
            path = os.path.join(dirpath, filename)
            rel = os.path.relpath(path, out_dir).replace(os.sep, "/")
            shot = _compare_shot(game, scene, rel, path, out_dir, update, platform)
            shots.append(shot)
    if not shots:
        return SceneResult(scene.name, "fail", "script produced no screenshots (use 'screenshot {out}/name.bmp')",
                           duration=time.time() - started)
    produced = {os.path.splitext(s.name)[0] for s in shots}
    golden_dir = os.path.join(game.dir, "tests", "render", "golden", scene.name)
    if os.path.isdir(golden_dir):
        platforms = ("win32", "linux", "darwin")
        for dirpath, dirnames, filenames in os.walk(golden_dir):
            dirnames.sort()
            for filename in sorted(filenames):
                if not filename.lower().endswith(".png"):
                    continue
                path = os.path.join(dirpath, filename)
                rel = os.path.relpath(path, golden_dir).replace(os.sep, "/")
                stem = os.path.splitext(rel)[0]
                head, _, tail = stem.rpartition(".")
                if head and tail in platforms:
                    stem = head
                if stem not in produced:
                    shots.append(ShotResult(
                        name=rel, status="fail", actual="", golden=path,
                        detail=f"golden {os.path.relpath(path, game.dir)} has no matching screenshot in this scene "
                               f"(remove it or capture it again)"))
    status = "fail" if any(s.status == "fail" for s in shots) else ("update" if update else "pass")
    return SceneResult(scene.name, status, shots=shots, duration=time.time() - started)


def run_project(project, update=False, only=None, build=True, source=None, platform=False,
                skip_missing=False, log=print):
    """Build (unless disabled) and run the golden scenes of one project."""
    game = config.load(project)
    result = ProjectResult(project=game.dir, name=game.name, status="pass")
    if build:
        started = time.time()
        try:
            build_mod.build(game, quiet=True, source=source)
        except extract.SourceError as e:
            if skip_missing:
                result.status = "skip"
                result.detail = str(e).splitlines()[0]
                log(f"SKIP  {game.name}: {result.detail}")
                return result
            raise RenderError(str(e)) from e
        result.build_seconds = time.time() - started
    if not os.path.exists(game.exe_path):
        raise RenderError(f"{game.dir}: executable not found: {game.exe_path} (build the project first)")
    scenes = load_suite(game)
    if only:
        known = {s.name for s in scenes}
        missing = sorted(set(only) - known)
        if missing:
            raise RenderError(f"{game.dir}: unknown scene(s) {', '.join(missing)} (available: {', '.join(sorted(known))})")
        scenes = [s for s in scenes if s.name in set(only)]
    log(f"RUN   {game.name} ({len(scenes)} scene(s){', built in %.1fs' % result.build_seconds if build else ''})")
    for scene in scenes:
        scene_result = _run_scene(game, scene, update, platform)
        result.scenes.append(scene_result)
        if scene_result.status == "fail":
            log(f"FAIL  {game.name}/{scene.name} ({scene_result.duration:.2f}s)")
            if scene_result.detail:
                for line in scene_result.detail.splitlines():
                    log(f"      {line}")
        else:
            label = "WROTE" if scene_result.status == "update" else "PASS "
            log(f"{label} {game.name}/{scene.name} ({scene_result.duration:.2f}s)")
        for shot in scene_result.shots:
            if shot.status in ("fail", "update"):
                log(f"      {shot.name}: {shot.detail}")
    statuses = [s.status for s in result.scenes]
    if "fail" in statuses:
        result.status = "fail"
    elif update and any(sh.status == "update" for sh in result.shots):
        result.status = "update"
    return result


def render(projects, update=False, only=None, build=True, source=None, platform=False,
           skip_missing=False, log=print):
    """Run scenes for several projects; returns (results, ok)."""
    if source and len(projects) != 1:
        raise RenderError("--source takes exactly one project")
    results = []
    ok = True
    for project in projects:
        try:
            result = run_project(project, update=update, only=only, build=build, source=source,
                                 platform=platform, skip_missing=skip_missing, log=log)
        except (config.ConfigError, extract.SourceError, build_mod.BuildError, RenderError) as e:
            name = os.path.basename(os.path.abspath(project))
            result = ProjectResult(project=project, name=name, status="fail", detail=str(e))
            log(f"FAIL  {name}")
            for line in str(e).splitlines():
                log(f"      {line}")
            results.append(result)
            ok = False
            continue
        results.append(result)
        if result.status == "fail":
            ok = False
    return results, ok
