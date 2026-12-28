"""The parts of `centris android` that need no Android SDK."""
import io
import os
import struct
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
import zlib
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from centris import android, build, config
from centris.icon import IconImage

NAMESPACE = "{http://schemas.android.com/apk/res/android}"


def project(folder, text='[game]\nname = "Some Game"\n'):
    with open(os.path.join(folder, "game.toml"), "w", encoding="utf-8") as f:
        f.write(text)
    return config.load(folder)


class TemporaryFolderTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="centris-android-test-")
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name


class ConfigTest(TemporaryFolderTest):
    def test_defaults(self):
        self.assertEqual(project(self.tmp).android, config.AndroidConfig("org.centris.somegame", "1.0", 1))

    def test_a_package_name_may_not_start_with_a_digit(self):
        self.assertEqual(project(self.tmp, '[game]\nname = "3 Games"\n').android.package, "org.centris.app3games")

    def test_settings(self):
        game = project(self.tmp, '[game]\nname = "G"\n[android]\npackage = "a.b_1"\nversion_name = "2.1"\nversion_code = 7\n')
        self.assertEqual(game.android, config.AndroidConfig("a.b_1", "2.1", 7))

    def test_bad_settings_are_rejected(self):
        for setting in ('package = "nodots"', 'package = "a.1b"', 'package = "a.b;c"', "version_code = 0", "version_code = true",
                        'name = "x"'):
            with self.subTest(setting), self.assertRaises(config.ConfigError):
                project(self.tmp, f'[game]\nname = "G"\n[android]\n{setting}\n')


class ManifestTest(TemporaryFolderTest):
    def manifest(self, name, **kw):
        return ET.fromstring(android.manifest(project(self.tmp, f"[game]\nname = '{name}'\n"), **kw))

    def test_names_are_escaped(self):
        app = self.manifest('@Cats & "Dogs"', has_icon=False, debug=False).find("application")
        self.assertEqual(app.get(NAMESPACE + "label"), '\\@Cats & "Dogs"')
        self.assertIsNone(app.get(NAMESPACE + "icon"))

    def test_only_a_debug_build_is_debuggable(self):
        for debug in (False, True):
            app = self.manifest("G", has_icon=True, debug=debug).find("application")
            self.assertEqual(app.get(NAMESPACE + "debuggable"), str(debug).lower())

    def test_the_activity_is_the_one_in_the_java_source(self):
        activity = self.manifest("G", has_icon=True, debug=False).find("application/activity").get(NAMESPACE + "name")
        self.assertTrue(os.path.exists(os.path.join(android.APP, "java", *activity.split(".")) + ".java"))


class DataArchiveTest(TemporaryFolderTest):
    def test_sidecars_are_kept(self):
        game = project(self.tmp)
        folder = os.path.join(game.build_dir, "files", "Levels")
        os.makedirs(folder)
        for name in ("One", ".One.rsrc"):
            with open(os.path.join(folder, name), "w") as f:
                f.write(name)
        path = os.path.join(self.tmp, "data.zip")
        android.write_data_archive(game, path)
        with zipfile.ZipFile(path) as z:
            self.assertEqual(sorted(z.namelist()), ["SomeGameData/Levels/.One.rsrc", "SomeGameData/Levels/One"])


class LauncherIconTest(unittest.TestCase):
    def test_the_largest_icon_is_enlarged_and_centred(self):
        red, blue = b"\xff\0\0\xff", b"\0\0\xff\xff"
        png = android.launcher_icon([IconImage(16, 16, blue * 256), IconImage(128, 128, red * 128 * 128)])
        self.assertEqual(struct.unpack(">II", png[16:24]), (192, 192))
        size = struct.unpack(">I", png[33:37])[0]
        rows = zlib.decompress(png[41:41 + size])
        stride = 1 + 192 * 4
        self.assertEqual(rows[96 * stride + 1 + 31 * 4:][:8], b"\0" * 4 + red)
        self.assertEqual(rows[96 * stride + 1 + 159 * 4:][:8], red + b"\0" * 4)


class ToolkitTest(TemporaryFolderTest):
    def sdk(self, *folders):
        for folder in folders:
            os.makedirs(os.path.join(self.tmp, *folder.split("/")))
        env = {k: v for k, v in os.environ.items() if not k.startswith("ANDROID_")}
        return mock.patch.dict(os.environ, env | {"ANDROID_HOME": self.tmp}, clear=True)

    def test_the_newest_versions_are_used(self):
        folders = ["platforms/android-9", "platforms/android-35", "build-tools/9.0.0", "build-tools/35.0.1", "ndk/27.2.1", "ndk/27.10.0"]
        with self.sdk(*folders), \
                mock.patch.object(android, "jdk_program", side_effect=lambda name: name):
            kit = android.find_toolkit()
        self.assertEqual(kit.platform_jar, os.path.join(self.tmp, "platforms", "android-35", "android.jar"))
        self.assertEqual(kit.build_tools, os.path.join(self.tmp, "build-tools", "35.0.1"))
        self.assertEqual(kit.ndk, os.path.join(self.tmp, "ndk", "27.10.0"))

    def test_what_is_missing_is_named(self):
        with self.sdk("platforms/android-35", "build-tools/35.0.0"), self.assertRaisesRegex(android.AndroidError, "no NDK.*sdkmanager"):
            android.find_toolkit()


class FetchTest(TemporaryFolderTest):
    def test_a_changed_download_is_refused(self):
        with mock.patch.object(android.urllib.request, "urlopen", return_value=io.BytesIO(b"not the archive")), \
                self.assertRaisesRegex(android.AndroidError, "checksum mismatch"):
            android.fetch(android.SDL2, self.tmp)
        self.assertEqual(os.listdir(self.tmp), [])


class CrossBuildTest(TemporaryFolderTest):
    def test_a_cross_build_links_a_shared_library_with_its_own_objects(self):
        game = project(self.tmp)
        gen = os.path.join(game.build_dir, "gen")
        os.makedirs(gen)
        with open(os.path.join(gen, "game.c"), "w") as f:
            f.write("")
        target = build.CrossTarget("other", ["cross-cc", "--target=other"], ["-fsigned-char"], {"include": "sdl", "libs": ["libSDL2.so"]},
                                   {"include": "ft", "libs": ["libfreetype.a"]}, ["-llog"])
        done = mock.Mock(returncode=0, stdout="", stderr="")
        with mock.patch.object(build, "generate", return_value=("m68k", None)), \
                mock.patch.object(build.subprocess, "run", return_value=done) as run:
            build.build(game, exe="libmain.so", target=target, quiet=True)
        commands = [c.args[0] for c in run.call_args_list]
        self.assertTrue(all(c[:2] == target.compiler for c in commands))
        self.assertIn("-shared", commands[-1])
        self.assertLess(commands[-1].index("-llog"), commands[-1].index("libSDL2.so"))
        for command in commands[:-1]:
            self.assertIn("-fsigned-char", command)
            self.assertNotIn("plat_win32.c", command[command.index("-c") + 1])
            self.assertIn(os.path.join("obj", "other"), command[-1])


if __name__ == "__main__":
    unittest.main()
