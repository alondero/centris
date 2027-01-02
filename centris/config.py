"""game.toml: everything that differs between one recompiled game and the next.

A game project is a folder holding game.toml and, optionally, C hooks, a custom extractor and
test scripts. See docs/porting-guide.md for the walk-through and docs/game-toml.md for every key.
"""
import os
import re
import tomllib
from dataclasses import dataclass, field

from .m68k.program import Patch
from .m68k.unpack import PACKINGS


class ConfigError(Exception):
    pass


@dataclass
class Source:
    archive: str | None = None
    app: str | None = None
    extract: str | None = None
    files: list = field(default_factory=list)
    rsrc_sha256: str | None = None
    data_sha256: str | None = None


@dataclass
class CodeModule:
    """Position-independent 68k code that the program loads into the heap and calls."""
    file: str | None = None
    resource: str | None = None
    ids: list | None = None
    entries: list = field(default_factory=lambda: [0])
    packing: str | None = None


@dataclass
class M68kConfig:
    patches: list = field(default_factory=list)
    switch_helpers: dict | None = None
    extra_entries: list = field(default_factory=list)
    modules: list = field(default_factory=list)


@dataclass
class PpcFragment:
    """PEF containers in resources that the program loads with GetMemFragment."""
    resource: str
    ids: list | None = None


@dataclass
class PpcConfig:
    patches: list = field(default_factory=list)
    fragments: list = field(default_factory=list)


@dataclass
class Dock:
    """A window that keeps its place in the single-window layout."""
    window: str
    edge: str


@dataclass
class Cursor:
    """A picture shown in place of one of the program's own pointers."""
    id: int
    image: str
    hotspot: tuple


@dataclass
class Preference:
    """A check-marked menu item of the program, offered in the Preferences window."""
    menu: str
    item: str
    label: str
    hint: str | None
    default: bool | None


ORIGINAL_ICON = "original"


@dataclass
class AndroidConfig:
    package: str
    version_name: str = "1.0"
    version_code: int = 1
    icon: str | None = None


MENU_BAR_HEIGHT = 20
FRAMINGS = ("fill", "ambient", "screen")
PICTURES = ("sharp", "smooth", "whole", "redrawn", "vintage")


@dataclass
class Playfield:
    rect: tuple
    framing: str = "fill"


@dataclass
class Game:
    dir: str
    name: str
    exe: str
    data_dir: str
    default_save: str
    cpu: str | None
    scale: int
    controls: str
    backend: str
    enhancements_menu: bool
    screen_depth: int
    null_event_ms: int
    screen: tuple | None
    hooks: list
    init: str | None
    source: Source
    m68k: M68kConfig
    ppc: PpcConfig
    android: AndroidConfig
    embed_original: bool = True
    window_icon: bool = True
    work_dir: str | None = None
    stage: str = "windows"
    accent: int | None = None
    docks: list = field(default_factory=list)
    cursors: list = field(default_factory=list)
    preferences: list = field(default_factory=list)
    playfield: Playfield | None = None
    picture: str = "sharp"

    @property
    def build_dir(self):
        return self.work_dir or os.path.join(self.dir, "build")

    @property
    def exe_path(self):
        return os.path.join(self.dir, self.exe + (".exe" if os.name == "nt" else ""))

    def path(self, rel):
        return rel if os.path.isabs(rel) else os.path.join(self.dir, rel)


def _hex_bytes(value, where):
    try:
        return bytes.fromhex(value.replace(" ", ""))
    except ValueError:
        raise ConfigError(f"{where}: not a hex string: {value!r}") from None


def _sha256_pin(value, key):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", value):
        raise ConfigError(f"[source] {key}: must be 64 hexadecimal characters")
    return value.lower()


def _patches(items, where):
    out = []
    for i, p in enumerate(items):
        at = f"{where}[{i}]"
        for key in ("address", "expect", "replace"):
            if key not in p:
                raise ConfigError(f"{at}: missing '{key}'")
        out.append(Patch(int(p["address"]), _hex_bytes(p["expect"], at), _hex_bytes(p["replace"], at),
                         p.get("comment", "")))
    return out


def _modules(items, game_dir):
    out = []
    for i, item in enumerate(items):
        at = f"[[m68k.module]][{i}]"
        _check_keys(item, {"file", "resource", "ids", "entries", "packing"}, at)
        if ("file" in item) == ("resource" in item):
            raise ConfigError(f"{at}: needs either 'file' or 'resource'")
        if "ids" in item and "resource" not in item:
            raise ConfigError(f"{at}: 'ids' goes with 'resource'")
        if "resource" in item and len(item["resource"]) != 4:
            raise ConfigError(f"{at}: a resource type has four characters")
        if "packing" in item and ("resource" not in item or item["packing"] not in PACKINGS):
            raise ConfigError(f"{at}: 'packing' goes with 'resource' and is one of {', '.join(PACKINGS)}")
        out.append(CodeModule(os.path.join(game_dir, item["file"]) if "file" in item else None,
                              item.get("resource"), [int(n) for n in item["ids"]] if "ids" in item else None,
                              [int(e) for e in item.get("entries", [0])], item.get("packing")))
    return out


def _fragments(items):
    out = []
    for i, item in enumerate(items):
        at = f"[[ppc.fragment]][{i}]"
        _check_keys(item, {"resource", "ids"}, at)
        if "resource" not in item:
            raise ConfigError(f"{at}: missing 'resource'")
        if len(item["resource"]) != 4:
            raise ConfigError(f"{at}: a resource type has four characters")
        out.append(PpcFragment(item["resource"], [int(n) for n in item["ids"]] if "ids" in item else None))
    return out


def _required(item, keys, where):
    for key in keys:
        if key not in item:
            raise ConfigError(f"{where}: missing '{key}'")


def _docks(items):
    out = []
    for i, item in enumerate(items):
        at = f"[[runtime.dock]][{i}]"
        _check_keys(item, {"window", "edge"}, at)
        _required(item, ("window", "edge"), at)
        if item["edge"] not in ("left", "right", "fill"):
            raise ConfigError(f'{at}: edge must be "left", "right" or "fill"')
        out.append(Dock(str(item["window"]), item["edge"]))
    if out and sum(dock.edge == "fill" for dock in out) != 1:
        raise ConfigError('[[runtime.dock]]: exactly one window must have edge = "fill"')
    return out


def _cursors(items, game_dir):
    out = []
    for i, item in enumerate(items):
        at = f"[[runtime.cursor]][{i}]"
        _check_keys(item, {"id", "image", "hotspot"}, at)
        _required(item, ("id", "image", "hotspot"), at)
        hotspot = item["hotspot"]
        if not isinstance(hotspot, list) or len(hotspot) != 2 or not all(type(v) in (int, float) and v >= 0 for v in hotspot):
            raise ConfigError(f"{at}: hotspot must be [x, y] in pixels of the image")
        out.append(Cursor(int(item["id"]), os.path.join(game_dir, item["image"]), tuple(hotspot)))
    return out


def _preferences(items):
    out = []
    for i, item in enumerate(items):
        at = f"[[runtime.preference]][{i}]"
        _check_keys(item, {"menu", "item", "label", "hint", "default"}, at)
        _required(item, ("menu", "item"), at)
        default = item.get("default")
        if default is not None and not isinstance(default, bool):
            raise ConfigError(f"{at}: default must be true or false")
        for key in ("menu", "item"):
            try:
                item[key].encode("mac_roman")
            except (AttributeError, UnicodeEncodeError):
                raise ConfigError(f"{at}: {key} must be text in the Mac's own characters") from None
        if any((p.menu.lower(), p.item.lower()) == (item["menu"].lower(), item["item"].lower()) for p in out):
            raise ConfigError(f"{at}: {item['menu']}, {item['item']} is listed twice")
        out.append(Preference(item["menu"], item["item"], item.get("label", item["item"]), item.get("hint"), default))
    return out


def _playfield(table, screen, stage):
    """The part of a fixed Mac screen that holds the program's picture."""
    if table is None:
        return None
    _check_keys(table, {"rect", "framing"}, "[runtime.playfield]")
    _required(table, ("rect",), "[runtime.playfield]")
    if stage != "desktop" or not screen:
        raise ConfigError('[runtime.playfield] needs stage = "desktop" and a fixed screen')
    rect = table["rect"]
    if not isinstance(rect, list) or len(rect) != 4 or not all(type(v) is int for v in rect):
        raise ConfigError("[runtime.playfield] rect must be [left, top, right, bottom]")
    left, top, right, bottom = rect
    if not (0 <= left < right <= screen[0] and MENU_BAR_HEIGHT <= top < bottom <= screen[1]):
        raise ConfigError("[runtime.playfield] rect must lie on the screen, below the menu bar")
    framing = table.get("framing", "fill")
    if framing not in FRAMINGS:
        raise ConfigError(f"[runtime.playfield] framing must be one of {', '.join(FRAMINGS)}")
    return Playfield(tuple(rect), framing)


def _accent(value):
    if value is None:
        return None
    if not isinstance(value, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
        raise ConfigError('[runtime] accent must be a colour such as "#C9A24B"')
    return int(value[1:], 16)


def _android(table, slug):
    _check_keys(table, {"package", "version_name", "version_code", "icon"}, "[android]")
    package = table.get("package", f"org.centris.{slug if slug[0].isalpha() else 'app' + slug}")
    if not isinstance(package, str) or not re.fullmatch(r"[A-Za-z]\w*(\.[A-Za-z]\w*)+", package, re.ASCII):
        raise ConfigError('[android] package must be a name such as "org.example.game"')
    version_code = table.get("version_code", 1)
    if type(version_code) is not int or not 1 <= version_code <= 2100000000:
        raise ConfigError("[android] version_code must be a whole number from 1 to 2100000000")
    icon = table.get("icon")
    if icon is not None and (not isinstance(icon, str) or not icon):
        raise ConfigError("[android] icon must be the name of a PNG file, or \"original\"")
    return AndroidConfig(package, str(table.get("version_name", "1.0")), version_code, icon)


def _check_keys(table, allowed, where):
    unknown = sorted(set(table) - set(allowed))
    if unknown:
        raise ConfigError(f"{where}: unknown key(s) {', '.join(unknown)} (allowed: {', '.join(sorted(allowed))})")


def _merge(base, over):
    out = dict(base)
    for k, v in over.items():
        out[k] = _merge(out[k], v) if isinstance(v, dict) and isinstance(out.get(k), dict) else v
    return out


def load(path):
    """Load game.toml (a file or the folder holding it), overlaid with game.local.toml if present.

    game.local.toml is for machine-specific settings such as where your copy of the game is; it
    is not meant to be committed."""
    if os.path.isdir(path):
        path = os.path.join(path, "game.toml")
    if not os.path.exists(path):
        raise ConfigError(f"{path} not found")
    with open(path, "rb") as f:
        raw = tomllib.load(f)
    game_dir = os.path.dirname(os.path.abspath(path))
    local = os.path.join(game_dir, "game.local.toml")
    if os.path.exists(local):
        with open(local, "rb") as f:
            raw = _merge(raw, tomllib.load(f))

    _check_keys(raw, {"game", "source", "runtime", "m68k", "ppc", "android"}, "game.toml")
    g = raw.get("game", {})
    _check_keys(g, {"name", "exe", "data_dir", "default_save", "cpu"}, "[game]")
    if "name" not in g:
        raise ConfigError("[game]: missing 'name'")
    name = g["name"]
    slug = re.sub(r"[^a-z0-9]+", "", name.lower()) or "game"
    cpu = g.get("cpu")
    if cpu not in (None, "m68k", "ppc"):
        raise ConfigError("[game] cpu must be \"m68k\" or \"ppc\"")

    s = raw.get("source", {})
    _check_keys(s, {"archive", "app", "extract", "files", "rsrc_sha256", "data_sha256"}, "[source]")
    for i, item in enumerate(s.get("files", [])):
        _check_keys(item, {"from", "to"}, f"[[source.files]][{i}]")
        if "from" not in item:
            raise ConfigError(f"[[source.files]][{i}]: missing 'from'")
    source = Source(s.get("archive"), s.get("app"), s.get("extract"), list(s.get("files", [])),
                    _sha256_pin(s["rsrc_sha256"], "rsrc_sha256") if "rsrc_sha256" in s else None,
                    _sha256_pin(s["data_sha256"], "data_sha256") if "data_sha256" in s else None)

    r = raw.get("runtime", {})
    _check_keys(r, {"scale", "controls", "backend", "hooks", "init", "enhancements_menu", "screen_depth", "screen",
                    "null_event_ms", "stage", "accent", "dock", "cursor", "preference", "playfield", "picture"},
                "[runtime]")
    controls = r.get("controls", "classic")
    if controls not in ("classic", "modern"):
        raise ConfigError("[runtime] controls must be \"classic\" or \"modern\"")
    backend = r.get("backend", "auto")
    if backend not in ("auto", "win32", "sdl2"):
        raise ConfigError("[runtime] backend must be \"auto\", \"win32\" or \"sdl2\"")

    stage = r.get("stage", "windows")
    if stage not in ("windows", "desktop"):
        raise ConfigError("[runtime] stage must be \"windows\" or \"desktop\"")
    if stage == "desktop" and backend == "win32":
        raise ConfigError("[runtime] stage = \"desktop\" needs the sdl2 backend")

    picture = r.get("picture", "sharp")
    if picture not in PICTURES:
        raise ConfigError(f"[runtime] picture must be one of {', '.join(PICTURES)}")

    screen_depth = int(r.get("screen_depth", 32))
    if screen_depth not in (1, 2, 4, 8, 16, 32):
        raise ConfigError("[runtime] screen_depth must be 1, 2, 4, 8, 16 or 32")
    null_event_ms = int(r.get("null_event_ms", 0))
    if not 0 <= null_event_ms <= 1000:
        raise ConfigError("[runtime] null_event_ms must be between 0 and 1000")

    screen = None
    if "screen" in r:
        value = r["screen"]
        match = re.fullmatch(r"\s*(\d+)\s*[xX]\s*(\d+)\s*", value) if isinstance(value, str) else None
        if not match:
            raise ConfigError('[runtime] screen must be "WIDTHxHEIGHT", e.g. "640x480"')
        screen_w, screen_h = int(match.group(1)), int(match.group(2))
        if not (512 <= screen_w <= 4095 and 342 <= screen_h <= 4095):
            raise ConfigError("[runtime] screen must be between 512x342 and 4095x4095")
        screen = (screen_w, screen_h)

    m = raw.get("m68k", {})
    _check_keys(m, {"patch", "switch_helpers", "extra_entries", "module"}, "[m68k]")
    helpers = m.get("switch_helpers")
    if helpers is not None:
        for off, kind in helpers.items():
            if kind not in ("swtw", "swtl", "swtr"):
                raise ConfigError(f"[m68k.switch_helpers] {off}: kind must be swtw, swtl or swtr")
        helpers = {int(off, 0): kind for off, kind in helpers.items()}
    m68k = M68kConfig(_patches(m.get("patch", []), "[[m68k.patch]]"), helpers,
                      [int(e) for e in m.get("extra_entries", [])],
                      _modules(m.get("module", []), game_dir))

    p = raw.get("ppc", {})
    _check_keys(p, {"patch", "fragment"}, "[ppc]")
    ppc = PpcConfig(_patches(p.get("patch", []), "[[ppc.patch]]"), _fragments(p.get("fragment", [])))

    android = _android(raw.get("android", {}), slug)

    return Game(dir=game_dir, name=name, exe=g.get("exe", slug), data_dir=g.get("data_dir", name.replace(" ", "") + "Data"),
                default_save=g.get("default_save", name.replace(" ", "") + ".save"), cpu=cpu,
                scale=int(r.get("scale", 2)), controls=controls, backend=backend,
                enhancements_menu=bool(r.get("enhancements_menu", False)), screen_depth=screen_depth,
                null_event_ms=null_event_ms,
                screen=screen, hooks=list(r.get("hooks", [])), init=r.get("init"), source=source, m68k=m68k, ppc=ppc, android=android,
                stage=stage, accent=_accent(r.get("accent")), docks=_docks(r.get("dock", [])),
                cursors=_cursors(r.get("cursor", []), game_dir), preferences=_preferences(r.get("preference", [])),
                playfield=_playfield(r.get("playfield"), screen, stage), picture=picture)
