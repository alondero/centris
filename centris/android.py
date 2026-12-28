"""`centris android`: a game as an Android app (.apk), with a touch pointer and an on-screen keyboard.

    python -m centris android path/to/game

It needs a JDK and the Android SDK and NDK, but no Gradle. SDL2 and FreeType are downloaded once, checked
against a SHA-256 and compiled into a cache. The app asks for the player's copy of the original at
its first start, and holds nothing of it but its icon, if the project sets `[android] icon = "original"`.
"""
import concurrent.futures
import dataclasses
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
import zlib
from dataclasses import dataclass
from xml.sax.saxutils import quoteattr

from . import android_icon, android_import, build, extract
from .config import ORIGINAL_ICON
from .fetch_unar import cache_root
from .icon import application_icon
from .package import assert_without_original, original_files

WINDOWS = os.name == "nt"
MIN_API = 21
TARGET_API = 34
PAGE_SIZE = 16384
ABIS = {"arm64-v8a": "aarch64-linux-android", "x86_64": "x86_64-linux-android"}
APP = os.path.join(os.path.dirname(os.path.abspath(__file__)), "android_app")
ACTIVITY = "org.centris.CentrisActivity"
RECIPE = "original.recipe"
IMPORTER = "org.centris.OriginalImporter"
IMPORT_HEAP = "-Xmx256m"
DEBUG_KEY = {"alias": "androiddebugkey", "password": "android"}
CROSS_CFLAGS = ["-fPIC", "-fsigned-char", "-ffp-contract=off"]


@dataclass(frozen=True)
class Download:
    url: str
    sha256: str
    folder: str


SDL2 = Download("https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz",
                "5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165", "SDL2-2.32.10")
FREETYPE = Download("https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.tar.gz",
                    "bc5c898e4756d373e0d991bab053036c5eb2aa7c0d5c67e8662ddc6da40c4103", "freetype-VER-2-13-3")

FREETYPE_SOURCES = [
    "autofit/autofit.c", "base/ftbase.c", "base/ftbbox.c", "base/ftbitmap.c", "base/ftdebug.c", "base/ftglyph.c",
    "base/ftinit.c", "base/ftmm.c", "base/ftsynth.c", "base/ftsystem.c", "cff/cff.c", "gzip/ftgzip.c", "psaux/psaux.c",
    "pshinter/pshinter.c", "psnames/psnames.c", "raster/raster.c", "sfnt/sfnt.c", "smooth/smooth.c", "truetype/truetype.c",
]
FREETYPE_MODULES = """FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
FT_USE_MODULE( FT_Renderer_Class, ft_raster1_renderer_class )
"""

MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package={package}
    android:versionCode="{version_code}" android:versionName={version_name}>
    <uses-sdk android:minSdkVersion="{min_api}" android:targetSdkVersion="{target_api}" />
    <uses-feature android:glEsVersion="0x00020000" />
    <uses-feature android:name="android.hardware.touchscreen" android:required="false" />
    <uses-feature android:name="android.hardware.type.pc" android:required="false" />
    <application android:label={label}{icon} android:allowBackup="true" android:debuggable="{debuggable}"
        android:extractNativeLibs="true" android:hardwareAccelerated="true" android:isGame="true"
        android:theme="@android:style/Theme.DeviceDefault.NoActionBar.Fullscreen">
        <activity android:name="{activity}" android:exported="true" android:launchMode="singleTask"
            android:alwaysRetainTaskState="true" android:resizeableActivity="true"
            android:configChanges="layoutDirection|locale|orientation|uiMode|screenLayout|screenSize|smallestScreenSize|keyboard|keyboardHidden|navigation|density">
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
"""


class AndroidError(Exception):
    pass


def numeric_version(text):
    return tuple(int(n) for n in re.findall(r"\d+", text))


def newest(folder, wanted=lambda name: True):
    names = [n for n in os.listdir(folder) if wanted(n)] if os.path.isdir(folder) else []
    return os.path.join(folder, max(names, key=numeric_version)) if names else None


def run(command, cwd=None, env=None):
    r = subprocess.run(command, capture_output=True, text=True, errors="replace", cwd=cwd, env=env, stdin=subprocess.DEVNULL)
    if r.returncode:
        raise AndroidError(f"{os.path.basename(command[0])} failed\n{r.stdout}{r.stderr}")
    return r.stdout


@dataclass(frozen=True)
class Toolkit:
    """Where the Android SDK, NDK and JDK programs are."""
    platform_jar: str
    build_tools: str
    ndk: str
    java: str
    javac: str
    keytool: str

    def tool(self, name, windows_suffix=".exe"):
        return os.path.join(self.build_tools, name + (windows_suffix if WINDOWS else ""))

    @property
    def clang(self):
        host = newest(os.path.join(self.ndk, "toolchains", "llvm", "prebuilt"))
        if not host:
            raise AndroidError(f"no compiler in the NDK at {self.ndk}")
        return os.path.join(host, "bin", "clang" + (".exe" if WINDOWS else ""))

    @property
    def archiver(self):
        return os.path.join(os.path.dirname(self.clang), "llvm-ar" + (".exe" if WINDOWS else ""))

    @property
    def ndk_revision(self):
        with open(os.path.join(self.ndk, "source.properties"), encoding="utf-8") as f:
            return re.search(r"Pkg\.Revision\s*=\s*([\w.]+)", f.read()).group(1)


def jdk_program(name):
    home = os.environ.get("JAVA_HOME")
    if home:
        path = os.path.join(home, "bin", name + (".exe" if WINDOWS else ""))
        if os.path.exists(path):
            return path
    path = shutil.which(name)
    if not path:
        raise AndroidError(f"{name} not found: install a JDK (17 or later) or set JAVA_HOME")
    return path


def sdk_folder():
    default = {"nt": os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk")}.get(
        os.name, os.path.join(os.path.expanduser("~"), "Android", "Sdk"))
    for path in (os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"), default):
        if path and os.path.isdir(path):
            return path
    raise AndroidError("Android SDK not found: install it with Android Studio or the command-line tools and set ANDROID_HOME")


def find_toolkit():
    sdk = sdk_folder()
    advice = (f'run: sdkmanager "platforms;android-{TARGET_API}" "build-tools;{TARGET_API}.0.0" "ndk;27.2.12479018" '
              f"(SDK in {sdk})")
    platform = newest(os.path.join(sdk, "platforms"), lambda n: re.fullmatch(r"android-\d+(\.\d+)?", n))
    if not platform or numeric_version(os.path.basename(platform))[0] < TARGET_API:
        raise AndroidError(f"the SDK has no platform {TARGET_API} or later; {advice}")
    tools = newest(os.path.join(sdk, "build-tools"), lambda n: re.fullmatch(r"[\d.]+", n))
    if not tools:
        raise AndroidError(f"the SDK has no build-tools; {advice}")
    ndk = next((p for p in (os.environ.get("ANDROID_NDK_HOME"), os.environ.get("ANDROID_NDK_ROOT"),
                            newest(os.path.join(sdk, "ndk"))) if p and os.path.isdir(p)), None)
    if not ndk:
        raise AndroidError(f"the SDK has no NDK; {advice}")
    return Toolkit(os.path.join(platform, "android.jar"), tools, ndk, jdk_program("java"), jdk_program("javac"), jdk_program("keytool"))


def fetch(download, folder):
    """The unpacked source, downloaded and checked the first time."""
    target = os.path.join(folder, download.folder)
    if os.path.isdir(target):
        return target
    os.makedirs(folder, exist_ok=True)
    print(f"fetching {download.url}")
    with urllib.request.urlopen(download.url) as resp:
        data = resp.read()
    digest = hashlib.sha256(data).hexdigest()
    if digest != download.sha256:
        raise AndroidError(f"{download.url}: checksum mismatch: {digest}")
    archive, partial = target + ".tar.gz", target + ".partial"
    with open(archive, "wb") as f:
        f.write(data)
    shutil.rmtree(partial, ignore_errors=True)
    with tarfile.open(archive) as t:
        t.extractall(partial, filter="data")
    os.replace(os.path.join(partial, download.folder), target)
    os.rmdir(partial)
    os.remove(archive)
    return target


def compiler_for(kit, abi):
    return [kit.clang, f"--target={ABIS[abi]}{MIN_API}"]


def build_sdl(kit, source, abi, out):
    library = os.path.join(out, "libs", abi, "libSDL2.so")
    if os.path.exists(library):
        return library
    print(f"compiling SDL2 for {abi}")
    run([os.path.join(kit.ndk, "ndk-build" + (".cmd" if WINDOWS else "")), "NDK_PROJECT_PATH=null",
         f"NDK_OUT={os.path.join(out, 'obj')}", f"NDK_LIBS_OUT={os.path.join(out, 'libs')}",
         f"APP_BUILD_SCRIPT={os.path.join(source, 'Android.mk')}", f"APP_ABI={abi}", f"APP_PLATFORM=android-{MIN_API}",
         "APP_MODULES=SDL2", "APP_OPTIM=release", f"APP_LDFLAGS=-Wl,-z,max-page-size={PAGE_SIZE}",
         f"-j{os.cpu_count() or 4}"], cwd=out)
    return library


def build_freetype(kit, source, abi, out):
    library = os.path.join(out, "libfreetype.a")
    if os.path.exists(library):
        return library
    print(f"compiling FreeType for {abi}")
    with open(os.path.join(out, "centris_ftmodule.h"), "w", encoding="utf-8") as f:
        f.write(FREETYPE_MODULES)
    flags = ["-O2", "-fPIC", "-DFT2_BUILD_LIBRARY", "-DHAVE_UNISTD_H", "-DHAVE_FCNTL_H",
             "-DFT_CONFIG_MODULES_H=<centris_ftmodule.h>", "-I", out, "-I", os.path.join(source, "include")]

    def compile_one(name):
        obj = os.path.join(out, "ft_" + os.path.basename(name)[:-2] + ".o")
        run([*compiler_for(kit, abi), *flags, "-c", os.path.join(source, "src", *name.split("/")), "-o", obj])
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        objects = list(ex.map(compile_one, FREETYPE_SOURCES))
    partial = library + ".partial"
    if os.path.exists(partial):
        os.remove(partial)
    run([kit.archiver, "rcs", partial, *objects])
    os.replace(partial, library)
    return library


def cross_target(kit, abi, sources, cache):
    out = os.path.join(cache, f"ndk-{kit.ndk_revision}-api{MIN_API}-{SDL2.folder}-{FREETYPE.folder}", abi)
    os.makedirs(out, exist_ok=True)
    sdl, freetype = build_sdl(kit, sources[SDL2], abi, out), build_freetype(kit, sources[FREETYPE], abi, out)
    return build.CrossTarget(
        name=f"android-{abi}", compiler=compiler_for(kit, abi), cflags=CROSS_CFLAGS,
        sdl={"include": os.path.join(sources[SDL2], "include"), "libs": [sdl], "library": sdl},
        freetype={"include": os.path.join(sources[FREETYPE], "include"), "libs": [freetype]},
        link=["-Wl,-soname,libmain.so", "-Wl,--no-undefined", f"-Wl,-z,max-page-size={PAGE_SIZE}", "-llog", "-landroid", "-lm"])


def resource_text(text):
    """Text as an Android resource file writes it: a leading @ or ? would name a resource."""
    escaped = text.replace("\\", "\\\\")
    return "\\" + escaped if escaped[:1] in ("@", "?") else escaped


def manifest(game, debug):
    return MANIFEST.format(package=quoteattr(game.android.package), version_code=game.android.version_code,
                           version_name=quoteattr(game.android.version_name), min_api=MIN_API, target_api=TARGET_API,
                           label=quoteattr(resource_text(game.name)),
                           icon=' android:icon="@mipmap/icon"' if game.android.icon else "", debuggable="true" if debug else "false",
                           activity=ACTIVITY)


def java_files(folder):
    return sorted(os.path.join(base, n) for base, _, names in os.walk(folder) for n in names if n.endswith(".java"))


def compile_java(kit, sdl_source, work):
    """The class folder and classes.dex with SDL's own Java half and the activity that extends it."""
    classes, jar, dex = (os.path.join(work, n) for n in ("classes", "classes.jar", "dex"))
    for folder in (classes, dex):
        shutil.rmtree(folder, ignore_errors=True)
        os.makedirs(folder)
    sources = java_files(os.path.join(sdl_source, "android-project", "app", "src", "main", "java"))
    sources += java_files(os.path.join(APP, "java"))
    run([kit.javac, "-nowarn", "-parameters", "-Xlint:-options", "-encoding", "UTF-8", "-source", "8", "-target", "8",
         "-bootclasspath", os.pathsep.join([kit.platform_jar, os.path.join(kit.build_tools, "core-lambda-stubs.jar")]),
         "-d", classes, *sources])
    with zipfile.ZipFile(jar, "w") as z:
        for base, _, names in os.walk(classes):
            for name in sorted(names):
                full = os.path.join(base, name)
                z.write(full, os.path.relpath(full, classes).replace(os.sep, "/"))
    run([kit.tool("d8", ".bat"), "--release", "--min-api", str(MIN_API), "--lib", kit.platform_jar, "--output", dex, jar])
    return classes, os.path.join(dex, "classes.dex")


def signing_options(kit):
    """The key named by CENTRIS_KEYSTORE, or Android's usual debug key, made when there is none."""
    store = os.environ.get("CENTRIS_KEYSTORE")
    if store:
        if not os.path.exists(store):
            raise AndroidError(f"CENTRIS_KEYSTORE: {store} not found")
        if "CENTRIS_KEYSTORE_PASSWORD" not in os.environ:
            raise AndroidError("set CENTRIS_KEYSTORE_PASSWORD to the password of CENTRIS_KEYSTORE")
        alias = os.environ.get("CENTRIS_KEY_ALIAS")
        return ["--ks", store, "--ks-pass", "env:CENTRIS_KEYSTORE_PASSWORD", *(["--ks-key-alias", alias] if alias else [])]
    alias, password = DEBUG_KEY["alias"], DEBUG_KEY["password"]
    store = os.path.join(os.path.expanduser("~"), ".android", "debug.keystore")
    if not os.path.exists(store):
        os.makedirs(os.path.dirname(store), exist_ok=True)
        run([kit.keytool, "-genkeypair", "-keystore", store, "-storepass", password, "-keypass", password, "-alias", alias,
             "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000", "-dname", "CN=Android Debug,O=Android,C=US"])
    return ["--ks", store, "--ks-pass", f"pass:{password}", "--ks-key-alias", alias, "--key-pass", f"pass:{password}"]


def write_recipe(game, source, path):
    """Write the recipe that makes the game's files from the player's copy."""
    recipe = android_import.make_recipe(game, source)
    with open(path, "wb") as f:
        f.write(recipe)
    assert_without_original(path, android_import.program_forks(game) + original_files(game)[1:])
    with open(path, "wb") as f:
        f.write(zlib.compress(recipe, 9))
    for module in game.m68k.modules:
        if module.file or module.packing:
            name = os.path.basename(module.file or module.resource)
            print(f"note: the app holds the code of the module {name}, which the player's copy has only packed")


def assert_imports(kit, game, source, classes, recipe):
    """Run the app's own importer on this copy: it must make exactly the files of an ordinary build."""
    with tempfile.TemporaryDirectory(prefix="centris-android-") as folder:
        r = subprocess.run([kit.java, IMPORT_HEAP, "-cp", classes, IMPORTER, source, recipe, folder], capture_output=True, text=True,
                           errors="replace")
        if r.returncode:
            raise AndroidError(f"the app cannot import {source}: {r.stderr.strip()}")
        for name, content in android_import.imported_files(game).items():
            if android_import.read(os.path.join(folder, *name.split("/"))) != content:
                raise AndroidError(f"the app imports {name} incorrectly from {source}")


def write_icon(game, forks, resources):
    """Write the launcher icon game.toml names, a PNG file or the original's own, into the resource folder."""
    if game.android.icon == ORIGINAL_ICON:
        try:
            android_icon.write_resources(next(filter(None, map(application_icon, forks)), []), resources)
        except android_icon.IconError as e:
            raise AndroidError(f"[android] icon: {e}") from None
        return
    png = os.path.join(resources, "mipmap-xxxhdpi", "icon.png")
    os.makedirs(os.path.dirname(png), exist_ok=True)
    shutil.copyfile(game.path(game.android.icon), png)


def assemble(kit, game, forks, libraries, dex, recipe, work, debug, apk):
    """Pack the native libraries {abi: [files]}, the Java code, the recipe and the icon, then align and sign."""
    bare, aligned = (os.path.join(work, n) for n in ("bare.apk", "aligned.apk"))
    manifest_path = os.path.join(work, "AndroidManifest.xml")
    with open(manifest_path, "w", encoding="utf-8") as f:
        f.write(manifest(game, debug))
    link = [kit.tool("aapt2"), "link", "-o", bare, "-I", kit.platform_jar, "--manifest", manifest_path,
            "-A", os.path.dirname(recipe), "-0", "recipe"]
    if game.android.icon:
        resources, compiled = os.path.join(work, "res"), os.path.join(work, "res.zip")
        shutil.rmtree(resources, ignore_errors=True)
        write_icon(game, forks, resources)
        run([kit.tool("aapt2"), "compile", "--dir", resources, "-o", compiled])
        link.append(compiled)
    run(link)
    with zipfile.ZipFile(bare, "a", zipfile.ZIP_DEFLATED) as z:
        z.write(dex, "classes.dex")
        for abi, files in libraries.items():
            for file in files:
                z.write(file, f"lib/{abi}/{os.path.basename(file)}")
    run([kit.tool("zipalign"), "-f", "-p", "4", bare, aligned])
    run([kit.tool("apksigner", ".bat"), "sign", "--v4-signing-enabled", "false", *signing_options(kit), "--out", apk, aligned])
    return apk


def build_app(game, source=None, clean=False, abis=None, debug=False):
    """Build <exe>.apk in the project folder and return its path."""
    abis = abis or ["arm64-v8a"]
    if game.android.icon not in (None, ORIGINAL_ICON) and not os.path.isfile(game.path(game.android.icon)):
        raise AndroidError(f"[android] icon: {game.path(game.android.icon)} is not a file")
    source = extract.resolve_source(game, source)
    kit = find_toolkit()
    cache = os.path.join(cache_root(), "android")
    sources = {download: fetch(download, cache) for download in (SDL2, FREETYPE)}
    work = os.path.join(game.build_dir, "android")
    if clean:
        shutil.rmtree(work, ignore_errors=True)
    bare = dataclasses.replace(game, embed_original=False, window_icon=False, work_dir=os.path.join(work, "game"))
    libraries = {}
    for abi in abis:
        target = cross_target(kit, abi, sources, cache)
        folder = os.path.join(work, abi)
        os.makedirs(folder, exist_ok=True)
        main = build.build(bare, source=source, exe=os.path.join(folder, "libmain.so"), target=target, quiet=True)
        assert_without_original(main, original_files(bare))
        libraries[abi] = [main, target.sdl["library"]]
        print(f"compiled {game.name} for {abi}", file=sys.stderr)
    classes, dex = compile_java(kit, sources[SDL2], work)
    recipe = os.path.join(work, "assets", RECIPE)
    shutil.rmtree(os.path.dirname(recipe), ignore_errors=True)
    os.makedirs(os.path.dirname(recipe))
    write_recipe(bare, source, recipe)
    assert_imports(kit, bare, source, classes, recipe)
    forks = [android_import.read(p) for p in android_import.program_forks(bare)]
    return assemble(kit, game, forks, libraries, dex, recipe, work, debug, os.path.join(game.dir, game.exe + ".apk"))
