# 36. Import the original on the Android device

Status: accepted. Recorded 2026-12-28.

## Context

An app must not include the original; the player chooses their own copy on the first start. The desktop importer
([0033](0033-package-programs-without-the-original.md)) is a Python program that runs `unar`, and neither exists on Android.

## Decision

The app carries a recipe instead of an importer that knows Macintosh programs. Everything that needs the recompiler happens at build
time, and the device only finds files, checks them and copies pieces of them.

- `make_recipe` (`centris/android_import.py`): Names the forks to find by size and CRC, not by path, so a differently packed copy of the same release works. A project with its own `[source] extract` may take the program from where `archive.unpack` does not look; its forks are used as they are, and `assert_imports` finds out whether the app can reach them. `original.dat` and every document are listed as pieces of those forks and the bytes that differ, which are mostly relocated addresses and the jump table.
- `write_recipe` (`centris/android.py`): The leak check runs on the uncompressed recipe, against the program's own forks and its documents. It does not use `original.bin`, because that also holds tables the recompiler made.
- `assert_imports` (`centris/android.py`): The build runs the app's own Java importer on the source and compares every file, so an archive the app cannot read stops the build instead of the player.
- `MacContainers`, `StuffItLzHuffman`, `StuffItArsenic` (`centris/android_app/java`): Written for this project, with no Android classes so that they run in the tests. The format and its constant tables were learned from The Unarchiver's source. Only compression methods 0, 13 and 15 are read, which is what StuffIt 3 and later write.
- `readSegmentedArchives` (`MacContainers.java`): Installers on several floppies split one archive into numbered files. The segments are joined after everything else was searched, because they can be on different disk images. Their headers do not say how many there are, so a missing last disk is noticed from the length that the joined archive states.
- `writeFiles` (`OriginalImporter.java`): `original.dat` comes last and every file is renamed into place, so an interrupted import is asked for again. `replaceWith` deletes the old file only where a rename cannot replace one, which is Windows, where the build runs the importer; `java.nio.file.Files` needs Android 8. A document that exists is kept, because it may be a save.
- `importOriginal` (`CentrisActivity.java`): It blocks the program's thread, which has not opened a display yet. The system's file chooser grants access to the one file, so the app needs no storage permission. The chosen file is kept in the app's private folder, and tried first when an update needs a different `original.dat`.
- `AndroidConfig.icon` (`centris/config.py`): The Finder icon is the original's artwork, and Android fixes an app's icon when the app is built, so it cannot come from the player's copy. The app has Android's default icon unless the project supplies one, or sets `"original"` and so decides to publish that one picture.
- `write_resources` (`centris/android_icon.py`): Android 8 cuts icons to a circle or another shape. The Mac icon is enlarged by a whole number and stays inside the circle, on a plain background.

## Consequences

The app still contains the program's code translated to native instructions, as in 0033. Code that the original stores only packed
(`[[m68k.module]]` with `file` or `packing`) is not in any fork as it runs, so it stays in the recipe and the build says so. A new
release of the app that was built from another release of the original asks for that one.
