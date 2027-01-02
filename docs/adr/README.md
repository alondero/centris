# Architecture decision records

Why the code is the way it is. The code carries no comments (`scripts/lint_comments.py` enforces it), so a decision that
the code cannot show goes here. Each point names the symbol it governs: search this folder for a symbol before changing it.

To record a decision, extend the ADR it belongs to, or copy the headings of an existing one under the next number and add
it to this table. When a decision is reversed, rewrite the point in the same change as the code.

| ADR | Decision |
| --- | --- |
| [0001](0001-keep-the-library-generic-and-override-policy-through-hooks.md) | Keep the library generic and override policy through hooks |
| [0002](0002-lint-and-build-choices.md) | Lint and build choices |
| [0003](0003-read-archives-disk-images-and-icons-as-they-are-found.md) | Read archives, disk images and icons as they are found |
| [0004](0004-one-guest-address-space-with-pixels-above-24-bits.md) | One guest address space, with pixels above 24 bits |
| [0005](0005-recover-68k-control-flow-from-compiler-idioms.md) | Recover 68k control flow from compiler idioms |
| [0006](0006-load-68k-segments-the-way-their-linkers-laid-them-out.md) | Load 68k segments the way their linkers laid them out |
| [0007](0007-recognise-code-that-appears-only-at-run-time.md) | Recognise code that appears only at run time |
| [0008](0008-call-recompiled-window-and-control-definition-functions.md) | Call recompiled window and control definition functions |
| [0009](0009-recognise-powerpc-linker-glue-and-get-pc-idioms.md) | Recognise PowerPC linker glue and get-PC idioms |
| [0010](0010-one-toolbox-for-both-processors-joined-by-a-bridge.md) | One Toolbox for both processors, joined by a bridge |
| [0011](0011-virtual-time-in-headless-runs-and-polling-instead-of-interrupts.md) | Virtual time in headless runs, and polling instead of interrupts |
| [0012](0012-normalise-trap-numbers-before-looking-them-up.md) | Normalise trap numbers before looking them up |
| [0013](0013-support-programs-that-drive-the-hardware-directly.md) | Support programs that drive the hardware directly |
| [0014](0014-give-each-mac-window-its-own-pixels-and-a-native-window.md) | Give each Mac window its own pixels and a native window |
| [0015](0015-offer-the-desktop-geometry-and-the-standard-mac-modes.md) | Offer the desktop geometry and the standard Mac modes |
| [0016](0016-allocate-palette-entries-on-the-device-colour-table.md) | Allocate palette entries on the device colour table |
| [0017](0017-match-colours-exactly-and-keep-white-and-black-at-the-ends.md) | Match colours exactly and keep white and black at the ends |
| [0018](0018-follow-quickdraws-transfer-mode-and-pattern-rules.md) | Follow QuickDraw's transfer mode and pattern rules |
| [0019](0019-read-and-write-pictures-as-apple-documents-them.md) | Read and write pictures as Apple documents them |
| [0020](0020-compute-regions-on-span-lists.md) | Compute regions on span lists |
| [0021](0021-keep-text-as-wide-as-on-a-mac.md) | Keep text as wide as on a Mac |
| [0022](0022-map-mac-files-to-host-files-with-sidecars.md) | Map Mac files to host files with sidecars |
| [0023](0023-use-the-host-file-dialogs-for-standard-file.md) | Use the host file dialogs for Standard File |
| [0024](0024-keep-a-programs-changes-to-its-own-file-in-an-overlay.md) | Keep a program's changes to its own file in an overlay |
| [0025](0025-show-menus-natively-and-keep-the-mac-records.md) | Show menus natively and keep the Mac records |
| [0026](0026-match-the-dialog-list-and-text-state-that-programs-inspect.md) | Match the dialog, list and text state that programs inspect |
| [0027](0027-deliver-events-in-the-macs-order-and-limits.md) | Deliver events in the Mac's order and limits |
| [0028](0028-run-timer-and-retrace-callbacks-from-polling-points.md) | Run timer and retrace callbacks from polling points |
| [0029](0029-model-a-single-process-roman-script-mac.md) | Model a single-process, Roman-script Mac |
| [0030](0030-fit-mac-windows-into-the-native-desktop.md) | Fit Mac windows into the native desktop |
| [0031](0031-diagnostics-that-tell-drawing-from-recolouring.md) | Diagnostics that tell drawing from recolouring |
| [0032](0032-check-recompiled-code-against-an-emulator.md) | Check recompiled code against an emulator |
| [0033](0033-package-programs-without-the-original.md) | Package programs without the original |
| [0034](0034-compose-the-mac-screen-in-one-window-for-touch.md) | Compose the Mac screen in one window for touch |
| [0035](0035-build-android-apps-without-gradle.md) | Build Android apps without Gradle |
| [0036](0036-import-the-original-on-the-android-device.md) | Import the original on the Android device |
| [0037](0037-update-programs-to-tested-versions-of-centris.md) | Update programs to tested versions of centris |
| [0038](0038-follow-the-fragment-rules-for-weak-imports-and-routines.md) | Follow the fragment rules for weak imports and initialisation |
| [0039](0039-recompile-fragments-that-a-program-loads-from-memory.md) | Recompile fragments that a program loads from memory |
| [0040](0040-model-powerpc-overflow-reservations-and-fused-arithmetic.md) | Model PowerPC overflow, reservations and fused arithmetic |
| [0041](0041-play-sampled-sound-in-every-uncompressed-format.md) | Play sampled sound in every uncompressed format |
| [0042](0042-compose-the-mac-screen-in-one-window-on-the-desktop.md) | Compose the Mac screen in one window on the desktop |
| [0043](0043-keep-settings-in-one-registry-and-draw-preferences-ourselves.md) | Keep settings in one registry and draw Preferences ourselves |
| [0044](0044-show-the-programs-pointers-at-the-hosts-resolution.md) | Show the program's pointers at the host's resolution |
| [0045](0045-send-only-what-changed-and-rest-when-nothing-happens.md) | Send only what changed and rest when nothing happens |
| [0046](0046-show-the-playfield-and-hide-the-rest-of-the-mac-screen.md) | Show the playfield and hide the rest of the Mac screen |
| [0047](0047-enlarge-the-picture-without-shaders.md) | Enlarge the picture without shaders |
| [0048](0048-show-prompts-notices-and-questions-in-the-interface.md) | Show prompts, notices and questions in the interface |
