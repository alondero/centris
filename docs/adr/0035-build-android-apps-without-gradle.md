# 35. Build Android apps without Gradle

Status: accepted. Recorded 2026-12-28.

## Context

An app needs the recompiled program, SDL2 and FreeType for the device's processor, SDL's Java half and the program's documents. A
Gradle project would add a second build system, its plugin and its wrapper to a library that is a Python program.

## Decision

`centris android` calls the SDK's own tools (`ndk-build`, `clang`, `javac`, `d8`, `aapt2`, `zipalign`, `apksigner`).

- `CrossTarget` (`centris/build.py`): `build` compiles for another system with the same job list as an ordinary build, into its own object folder, and links a shared library.
- `CROSS_CFLAGS` (`centris/android.py`): `char` is unsigned on ARM and the compiler may fuse a multiplication and an addition there. Both are set to what the code was written and tested with on x86.
- `SDL2`, `FREETYPE` (`centris/android.py`): Sources are pinned by SHA-256 and built once per NDK into the user's cache. SDL2's version and its Java half come from the same archive, because they must match.
- `compile_java` (`centris/android.py`): `-parameters` is for `d8` 34 and earlier, which fail on the nameless parameters that JDK 21 records for anonymous classes otherwise. `core-lambda-stubs.jar` holds the lambda classes that `android.jar` leaves out.
- `write_data_archive` (`centris/android.py`): `aapt2` leaves out files whose name starts with a dot, which the resource fork sidecars do, so the documents travel in one zip.
- `unpackDocuments` (`CentrisActivity.java`): Documents are unpacked after each install or update, and never over a file that exists, which may be a save.
- `onDestroy` (`CentrisActivity.java`): The process ends with the activity. The runtime's state is static, so a second start in the same process would find the first one's, and SDL would wait on the main thread for a program that may be asking a question there.
- `close_app` (`runtime/plat_android.inc`): It is registered with `atexit` twice: early for failures during start-up, and again once the display is open, so that it ends the process before the graphics driver's own exit handlers run.
- `getArguments` (`CentrisActivity.java`): Other apps may start this one, so only a `--debug` build reads options from the intent.
- `send_output_to_system_log` (`runtime/plat_android.inc`): Android discards standard error, where the runtime reports.

## Consequences

An app embeds the original like every ordinary build and must not be shared. There is no Android form of `centris package`.
