"""Turn the user's copy of a game into the inputs of the recompiler, inside the game's build folder:

    build/app.rsrc    the application's resource fork (embedded in the executable)
    build/app.data    its data fork, when that is a PowerPC PEF container
    build/files/...   documents the game needs at run time, copied into its data folder
"""
import fnmatch
import hashlib
import importlib.util
import json
import os
import re
import shutil

from .formats import archive


class SourceError(Exception):
    pass


def resolve_source(game, override=None):
    """Where the user's copy of the game is: --source, CENTRIS_SOURCE, then [source] archive
    (from game.local.toml or game.toml), relative to the game folder."""
    path = override or os.environ.get("CENTRIS_SOURCE") or game.source.archive
    if not path:
        raise SourceError("no source given: set [source] archive in game.toml or game.local.toml, or pass --source")
    path = game.path(path)
    if not os.path.exists(path):
        raise SourceError(
            f"source not found: {path}\n\n"
            f"{game.name} is not part of this repository. Put your own copy of the original there, name it in\n"
            f"game.local.toml ([source] archive = \"...\") or pass it to the build with --source PATH.")
    return path


def _host_name(mac_name):
    return re.sub(r'[<>:"/\\|?*\x00-\x1f]', "_", mac_name)


def _run_custom(game, source):
    script = game.path(game.source.extract)
    spec = importlib.util.spec_from_file_location("game_extract", script)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    if not hasattr(mod, "extract"):
        raise SourceError(f"{script} must define extract(source_path) -> dict")
    out = mod.extract(source)
    if "rsrc" not in out:
        raise SourceError(f"{script}: extract() must return a dict with at least 'rsrc'")
    return out.get("rsrc"), out.get("data"), dict(out.get("files", {}))


def _run_generic(game, source):
    files = archive.unpack(source)
    try:
        app = archive.find_app(files, game.source.app)
    except LookupError as e:
        raise SourceError(str(e)) from None
    extra = {}
    for item in game.source.files:
        pattern, to = item["from"].lower(), item.get("to", "")
        for f in files:
            if f is app or not (f.data or f.rsrc):
                continue
            if fnmatch.fnmatchcase(f.path.lower(), pattern) or fnmatch.fnmatchcase(f.path.lower(), "*:" + pattern):
                rel = os.path.join(to, _host_name(f.name))
                extra[rel] = f.data
                directory, leaf = os.path.dirname(rel), os.path.basename(rel)
                if f.rsrc:
                    extra[os.path.join(directory, "." + leaf + ".rsrc")] = f.rsrc
                finder = bytes(f.type[:4]).ljust(4, b"?") + bytes(f.creator[:4]).ljust(4, b"?")
                extra[os.path.join(directory, "." + leaf + ".macfinder")] = finder + bytes(24)
    return app.rsrc, (app.data if app.is_pef else None), extra


def _verify_fork(data, expected, key, fork, where):
    actual = hashlib.sha256(data).hexdigest()
    if actual != expected:
        raise SourceError(
            f"{where}: {fork} SHA-256 mismatch ({key}): expected {expected}, got {actual}")


def _verify_cached_fork(path, expected, key, fork):
    if not os.path.exists(path):
        raise SourceError(f"{path}: {fork} is missing, but {key} is configured")
    with open(path, "rb") as f:
        _verify_fork(f.read(), expected, key, fork, path)


def ensure_inputs(game, source=None, force=False):
    """Extract once; later builds reuse build/ until the source changes or --clean is given.
    Returns (rsrc_path, data_path or None)."""
    build = game.build_dir
    rsrc_path = os.path.join(build, "app.rsrc")
    data_path = os.path.join(build, "app.data")
    files_dir = os.path.join(build, "files")
    stamp_path = os.path.join(build, "source.json")
    stamp = None
    if os.path.exists(stamp_path):
        with open(stamp_path, encoding="utf-8") as f:
            stamp = json.load(f)
    wrote = False
    if stamp and not force and os.path.exists(rsrc_path) and source is None \
            and not os.path.exists(game.path(game.source.archive or "")):
        # already extracted and the original is no longer around: keep using the extracted copy
        pass
    else:
        src = resolve_source(game, source)
        want = {"source": os.path.abspath(src), "mtime": os.path.getmtime(src), "app": game.source.app,
                "files": game.source.files, "extract": game.source.extract}
        if game.source.rsrc_sha256 is not None:
            want["rsrc_sha256"] = game.source.rsrc_sha256
        if game.source.data_sha256 is not None:
            want["data_sha256"] = game.source.data_sha256
        if force or stamp != want or not os.path.exists(rsrc_path):
            if game.source.extract:
                rsrc, data, extra = _run_custom(game, src)
            else:
                rsrc, data, extra = _run_generic(game, src)
            if not rsrc or len(rsrc) < 16:
                raise SourceError("the application has no resource fork")
            if game.source.rsrc_sha256 is not None:
                _verify_fork(rsrc, game.source.rsrc_sha256, "rsrc_sha256", "resource fork", src)
            if game.source.data_sha256 is not None:
                if not data:
                    raise SourceError(f"{src}: data_sha256 is configured but the application has no data fork")
                _verify_fork(data, game.source.data_sha256, "data_sha256", "data fork", src)
            os.makedirs(build, exist_ok=True)
            with open(rsrc_path, "wb") as f:
                f.write(rsrc)
            if os.path.exists(data_path):
                os.remove(data_path)
            if data:
                with open(data_path, "wb") as f:
                    f.write(data)
            shutil.rmtree(files_dir, ignore_errors=True)
            for rel, content in extra.items():
                dest = os.path.join(files_dir, rel)
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with open(dest, "wb") as f:
                    f.write(content)
            with open(stamp_path, "w", encoding="utf-8") as f:
                json.dump(want, f)
            wrote = True
    if not wrote:
        if game.source.rsrc_sha256 is not None:
            _verify_cached_fork(rsrc_path, game.source.rsrc_sha256, "rsrc_sha256", "resource fork")
        if game.source.data_sha256 is not None:
            _verify_cached_fork(data_path, game.source.data_sha256, "data_sha256", "data fork")
    return rsrc_path, (data_path if os.path.exists(data_path) else None)


def copy_data_files(game, data_dir=None):
    """Copy the extracted documents next to the executable, without touching newer user files."""
    files_dir = os.path.join(game.build_dir, "files")
    data_dir = data_dir or os.path.join(os.path.dirname(game.exe_path), game.data_dir)
    if not os.path.isdir(files_dir):
        return
    for dirpath, _, names in os.walk(files_dir):
        for name in names:
            src = os.path.join(dirpath, name)
            dst = os.path.join(data_dir, os.path.relpath(src, files_dir))
            if not os.path.exists(dst) or os.path.getsize(src) != os.path.getsize(dst):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(src, dst)
