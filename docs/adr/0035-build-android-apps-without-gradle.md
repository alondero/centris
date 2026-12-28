# 35. Build Android apps without Gradle

Status: accepted. Recorded 2026-12-28.

## Context

An app needs the recompiled program, SDL2 and FreeType for the device's processor, SDL's Java half. A
Gradle project would add a second build system, its plugin and its wrapper to a library that is a Python program.

## Decision

`centris android` calls the SDK's own tools (`ndk-build`, `clang`, `javac`, `d8`, `aapt2`, `zipalign`, `apksigner`).

- `CrossTarget` (`centris/build.py`): `build` compiles for another system with the same job list as an ordinary build, into its own object folder, and links a shared library.
- `CROSS_CFLAGS` (`centris/android.py`): `char` is unsigned on ARM and the compiler may fuse a multiplication and an addition there. Both are set to what the code was written and tested with on x86.
- `SDL2`, `FREETYPE` (`centris/android.py`): Sources are pinned by SHA-256 and built once per NDK into the user's cache. SDL2's version and its Java half come from the same archive, because they must match.
- `compile_java` (`centris/android.py`): `-parameters` is for `d8` 34 and earlier, which fail on the nameless parameters that JDK 21 records for anonymous classes otherwise. `core-lambda-stubs.jar` holds the lambda classes that `android.jar` leaves out.
- `onDestroy` (`CentrisActivity.java`): The process ends with the activity. The runtime's state is static, so a second start in the same process would find the first one's, and SDL would wait on the main thread for a program that may be asking a question there.
- `close_app` (`runtime/plat_android.inc`): It is registered with `atexit` twice: early for failures during start-up, and again once the display is open, so that it ends the process before the graphics driver's own exit handlers run.
- `rt_exit` (`runtime/core.c`): An `atexit` function cannot read the exit status and Android's C library has no `on_exit`, so every exit with a status other than 0 goes through `rt_exit`, which `close_app` passes on. `onDestroy` gives the program a second to end by itself when `closeApp` runs, or its kill would come first.
- `getArguments` (`CentrisActivity.java`): Other apps may start this one, so only a `--debug` build reads options from the intent.
- `send_output_to_system_log` (`runtime/plat_android.inc`): Android discards standard error, where the runtime reports. The thread that reads it uses no `FILE`: it would hold that stream's lock, and `fflush(NULL)` in `close_app` would wait for it for ever.

## Consequences

A build needs the SDK, the NDK and a JDK, but no project files besides `game.toml`. What an app does without the original is in
[0036](0036-import-the-original-on-the-android-device.md).
