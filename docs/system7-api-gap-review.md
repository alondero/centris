# Classic Mac System 7 graphics and connectivity API gap review

Date: 2026-12-18
Baseline: Centris 0.2 checkout at mousy-sneering-pith

## Scope

This review treats "this era" as the System 7 era a Centris-era Macintosh and its early
PowerPC successors were expected to support: roughly System 7.0 through 7.5.x and early
System 8, on 68k and PowerPC. It covers the graphics stacks of that era (QuickDraw /
Color QuickDraw / GWorlds, QuickTime, later QuickDraw GX/3D and Game Sprockets) and the
connectivity stacks (Device Manager and Serial Driver, AppleTalk, MacTCP, Open Transport,
and the device APIs around ADB/SCSI/MIDI).

The audit used the runtime registrations in runtime/*.c (428 TB(...) registrations), the
257 names in runtime/ppc_imports.inc, and the high-level routine lists in Apple's Inside
Macintosh: Imaging With QuickDraw and related books. The ranking assumes broad support
for real System 7-era applications and games; where a gap only blocks a particular class
of title, that is stated. It is provisional on the target corpus: a list dominated by early
68k titles or by late PowerPC titles can move items 6-9 relative to one another.

## Ranked gaps

### 1. QuickDraw / Color QuickDraw completeness, PowerPC parity and feature reporting — P0

**What exists.** The 68k path implements a useful core: ports, drawing, regions, patterns,
text, PICT resource playback, icons, blitting, most window/manager UI, and a small subset
of offscreen GWorld support through QDExtensions (runtime/qd.c). PowerPC has a smaller set
of named imports (runtime/ppc_imports.inc).

**What is missing.**

- **Core QuickDraw routines have no 68k handler.** Against the routine lists in Apple's
  QuickDraw reference, missing high-level families include:
  - filled and framed arcs and polygons: FrameArc, PaintArc, FillArc, EraseArc, InvertArc,
    OpenPoly, ClosePoly, FramePoly, PaintPoly, FillPoly, ErasePoly, InvertPoly, OffsetPoly,
    KillPoly;
  - FillOval, FillRoundRect;
  - colour pixel access: GetCPixel, SetCPixel;
  - mapping/scaling: ScalePt, MapPt, MapRect, MapRgn, MapPoly, PtToAngle;
  - flood/mask operations: SeedFill, SeedCFill, CalcMask, CalcCMask, CopyDeepMask;
  - Colour QuickDraw port/pixmap/pattern management such as SetPortPix, NewPixMap,
    CopyPixMap, DisposePixMap, InitCPort, CopyPixPat, MakeRGBPat, FillCRgn, FillCRoundRect,
    FillCOval, FillCArc, FillCPoly;
  - picture recording: OpenPicture, OpenCPicture, ClosePicture, PicComment (only resource
    lookup and playback exist in runtime/qd.c:1934-1943).
- **GWorlds are partial on 68k and absent on PowerPC.** runtime/qd.c:2006-2075 handles only
  selected QDExtensions selectors. UpdateGWorld, NewScreenBuffer, NewTempScreenBuffer,
  DisposeScreenBuffer, AllowPurgePixels, NoPurgePixels and PixMap32Bit are missing, and any
  other selector terminates with rt_fatal("unsupported QDExtensions selector ..."). On the
  PowerPC side there are **no imports at all** for NewGWorld, GetGWorld, SetGWorld,
  GetGWorldPixMap, LockPixels, GetPixBaseAddr, UpdateGWorld or DisposeGWorld; a PowerPC
  title using offscreen graphics worlds fails with "unimplemented import".
- **PowerPC lacks many QuickDraw calls the 68k runtime already has.** Examples: PaintOval,
  EraseOval, PaintRgn, FillRgn, EraseRgn, InvertRect, InvertOval, InvertRoundRect,
  FillCRect, GetPattern, GetCTable, NewPixPat, GetPixPat, SetPenState, HidePen, plus
  lower-level traps such as StdText, Line and Move. The import list is not a parity list
  for the trap runtime.
- **Feature detection gives wrong answers and differs by CPU.** On 68k, Gestalt('qd  ')
  returns 0x0230 and Gestalt('sysv') returns 0x0700; on PowerPC Gestalt('qd  ') returns **0**
  and 'sysv' returns 0x0880, while most other selectors return gestaltUnknownErr
  (runtime/extras.c:44-58, runtime/ppc_custom.c:484-495). The 68k path never answers 'qdrw'
  (gestaltHasDeepGWorlds, gestaltHasDirectPixMaps, etc.). Apple's Color QuickDraw summary
  defines gestalt32BitQD13 = 0x230, so a PowerPC title that checks the QuickDraw version is
  told that Color QuickDraw/32-bit QuickDraw is absent.
- **Rendering fidelity is still approximate.** CopyBits has no dither-copy handling (mode
  64 falls through as copy at runtime/qd.c:696), no CopyDeepMask, and colour transfer modes
  are limited to a small subset in ctx_put_rgb/ctx_put_bit (runtime/qd.c:230-266). GetPixel
  returns a 1-bit Boolean rather than a colour pixel (runtime/qd.c:1920-1931), and NewPixPat
  always creates a black pattern (runtime/qd.c:1989-1993).
- **PICT playback is partial.** runtime/qd.c:1187-1188 explicitly skips unsupported PICT
  opcodes after a one-time warning; recording is absent. This is tolerable for simple PICTs
  and not for complex ones.

**Why this is first.** Every classic Mac graphics program touches QuickDraw or GWorld. A
missing trap or PowerPC import stops the process at the first call (rt_fatal in
runtime/core.c:135-139, runtime/core_ppc.c:230). The wrong PowerPC Gestalt value can make a
program choose a fallback path or refuse to start before it reaches a missing routine.

**Minimum next step.** Make the QuickDraw reference routine list the coverage target: finish
the missing 68k routines that are common in games/UI (filled shapes, polygons, mapping,
colour pixels, CopyDeepMask, seed/mask, picture recording), bring QDExtensions to the full
GWorld reference set, add matching PPC imports/bridges, add correct Gestalt selectors and
feature bits on both CPUs, and add unit coverage for 1/2/4/8/16/32-bit ports and GWorlds.

### 2. Display model: full-screen, modes, page flipping and palettes — P0/P1

**What exists.** One virtual 640x480, 32-bit screen buffer (SCREEN_BUF_W/SCREEN_BUF_H in
runtime/runtime.h:258-259, map layout in centris/layout.py), with each Mac window owning a
32-bit pixel buffer and appearing as a captioned native window (runtime/wm.c:370-423,
runtime/plat_host_win32.inc:273-288).

**What is missing.**

- **No real display-mode/full-screen model.** All native windows get a caption (including
  dialog-style ones); there is no borderless/full-screen presentation, page flipping,
  vblank-locked presentation or resolution mode switching. SCREEN_BUF_W/H is hard-coded to
  640x480 even though --screen accepts larger values; the screen surface and window
  screen-pixel lookup are still 640x480 (runtime/qd.c:121-124, 141-146, runtime/wm.c:157-158).
- **Depth changes lie.** PowerPC SetDepth is a no-op returning 0; HasDepth reports any depth
  1/2/4/8/16/32 as available; TestDeviceAttribute always returns true
  (runtime/ppc_custom.c:137-144). GetDeviceList/device enumeration exposes only the one main
  device; GDevice creation/disposal is absent.
- **Palette animation does not work.** 68k AnimateEntry and AnimatePalette are parsed and
  discarded (runtime/extras.c:249-250), and PowerPC GetPalette, SetPalette and ActivatePalette
  are native no-ops (runtime/ppc_custom.c:145-153). Games using 8-bit indexed screens and
  colour cycling will render incorrectly even if the screen is reported as 8-bit.
- **No DrawSprocket.** The late-era game API for selecting a display, switching modes and
  page flipping is absent (see item 9).

**Why this is second.** 1990s Mac games commonly create a full-screen or fixed-size game
window, switch depth, and animate palettes; a windowed 640x480-only canvas with stub depth
and palette calls changes the game's display contract and breaks visual effects. This is
separate from the QuickDraw primitives in item 1, but the two should be designed together.

**Minimum next step.** Introduce a real GDevice/display model with multiple modes and
variable bounds/depth, a host presentation path that supports borderless full-screen and
double-buffered page flips, and a palette model that feeds indexed rendering and Animate*;
route it through plat_* hooks.

### 3. Frame timing and asynchronous callback plumbing: Time Manager, VBL, task pump — P0/P1

**What exists.** TickCount, Delay and WaitNextEvent pump host events, sound and virtual
time; sound completion is polled from sound_idle (runtime/event.c).

**What is missing.**

- **68k Time Manager and VBL Manager are absent.** InsTime, PrimeTime, RmvTime, VInstall,
  VRemove and VBL tasks have no registered handlers on 68k.
- **PowerPC Time Manager tasks are primed but never fired.** runtime/ppc_custom.c:437-468
  stores fire_tick values, but nothing ever checks or dispatches them; a game that uses a
  TMTask callback will wait forever.
- **No general deferred-callback pump.** There is no path from the event/tick loop to Time
  Manager callbacks, VBL tasks, or asynchronous I/O completion routines. This also blocks
  implementing Device Manager, AppleTalk, MacTCP and Open Transport properly, since those
  APIs rely on completion/notify routines.

**Why this is third.** Animation, frame pacing, input polling, sound completion and every
asynchronous networking API depend on this timing/callback layer. It is also the natural
place to keep headless runs deterministic, because virtual time already advances only in
ev_wait/Delay/polling.

**Minimum next step.** One timer/event queue advanced from ticks_update/ev_wait/Delay; VBL
tasks at the 60 Hz tick boundary; Time Manager task dispatch with guest_state_save/
guest_state_restore; and a documented callback context for async I/O completion routines.

### 4. Device Manager and Serial Driver foundation — P1

**What exists.** File Manager Open/Close/Read/Write/Create/Delete are backed by host files
(runtime/file.c:170-275); there is no Device Manager driver model.

**What is missing.**

- The OS traps **Control (A004), Status (A005) and KillIO (A006)** are named in
  centris/traps.py but have no runtime handler. There are also no asynchronous parameter
  block completions, and Open treats driver names as host file paths rather than looking up
  drivers/units.
- **Serial Driver** support is absent: OpenDriver('.AOut'), OpenDriver('.AIn'), SerReset,
  SerSetBuf, SerHShake, SerStatus, and read/write/control/status calls through the Device
  Manager. Apple documents the serial driver as the Device Manager driver interface for the
  modem and printer ports, with output opened before input (Inside Macintosh: Devices).
- **Direct-link and legacy connectivity** (null-modem play, modems, serial MIDI) therefore
  cannot work. More importantly, classic AppleTalk drivers (.MPP, .ATP, .XPP, .DSP) are
  opened and driven through the Device Manager, so this layer is a prerequisite for item 5
  as well.

**Why this is fourth.** It is the common transport foundation for serial links, AppleTalk
and any legacy driver-based API. It is also the lowest-level host abstraction needed before
networking code can be written against the rest of the runtime.

**Minimum next step.** Implement a Device Manager with driver/unit table, OpenDriver/
CloseDriver, synchronous and asynchronous PBRead/PBWrite/PBControl/PBStatus, KillIO, and
completion-proc dispatch from the item 3 pump. Add a host serial backend (pipes/TCP/loopback)
behind plat_*, with deterministic virtual ports in headless mode.

### 5. Classic AppleTalk stack — P1

**What exists.** Nothing: no AppleTalk trap registrations, no AppleTalk names in
centris/traps.py, no PowerPC imports.

**What is needed.** Apple's Inside Macintosh: Networking defines the AppleTalk Manager and
its protocol families. For peer games the practical subset is:

- **DDP** sockets and datagrams: POpenSkt, PCloseSkt, PWriteDDP, socket-listener callbacks,
  and address handling;
- **NBP** name registration/lookup/confirm/remove through the .MPP parameter block;
- **ATP** transactions: POpenATPSkt, PCloseATPSkt, PSendRequest, PGetRequest, PSendResponse,
  PAddResponse, and related request/reply handling;
- **ADSP** streams through the .DSP driver (Apple describes ADSP as the most commonly used
  AppleTalk transport protocol), including connection listener events;
- **ASP** for client/server sessions: ASPOpenSession, ASPUserWrite, etc., where titles need
  it;
- the supporting .MPP/.ATP/.XPP/.DSP driver open/setup calls and MPP utilities.

**Why this is high.** AppleTalk was built into System 7 and predates Open Transport as the
built-in local-network API; many 68k and early PowerPC multiplayer titles use it directly.
It is also the natural network abstraction for a deterministic virtual LAN in headless
runs.

**Minimum next step.** Implement a virtual AppleTalk network over host UDP/multicast (or a
local virtual bus for tests) behind a single transport backend; implement NBP directory and
the DDP/ADSP/ATP/ASP subset above over it; expose the PB variants synchronously first, then
via the item 3 callback pump. Run a headless virtual-peer test that needs no wall clock.

### 6. TCP/IP: MacTCP and Open Transport — P1

**What exists.** Nothing: no MacTCP, Open Transport or DNR symbols.

**What is needed, in era order.**

- **MacTCP** for the System 7.0–7.5 era. Its API is the TCPPB/UDPPB driver interface:
  TCPInit, TCPCreate, TCPActiveOpen/TCPPassiveOpen, TCPSend/TCPReceive, TCPClose,
  TCPRelease, plus resolver calls such as OpenResolver, StrToAddr, CloseResolver (Apple's
  TCPSend.c sample shows this call pattern). It is callback/notify driven and must map onto
  the Device Manager/async layer or a direct host-socket backend.
- **Open Transport** for System 7.5.3 onward and early PowerPC. Apple's TN1017 records
  System 7.5.3 as the general release of Open Transport 1.1, usable on 68030/68040 and
  PowerPC. The API is endpoint/provider based: InitOpenTransport, OTCreateConfiguration,
  OTOpenEndpoint/OTAsyncOpenEndpoint, OTBind, OTConnect, OTListen, OTAccept, OTSnd/OTRcv,
  OTLook, OTCloseProvider, name registration/lookup, and providers including TCP, UDP, DDP,
  ADSP and ATP/ASP. It supports both synchronous and asynchronous execution and its own
  notifier model, so it needs an event-loop integration distinct from the AppleTalk PB/driver
  path.
- **Backend.** Both APIs should sit on one host TCP/UDP/DNS backend behind plat_*, with
  deterministic virtual peers for headless tests. On PowerPC these are named shared-library
  imports, not A-line trap bridges, so they need native PPC wrappers in ppc_custom.c plus
  entries in ppc_imports.inc.

**Ordering note.** If the target set is early 68k Centris-era titles, MacTCP precedes Open
Transport; if it is late PowerPC titles (especially NetSprocket titles), Open Transport
precedes MacTCP. Implementing both over one socket backend avoids duplicating the transport.

### 7. QuickTime and media APIs — P1/P2

**What exists.** Nothing: no Movie Toolbox, Image Compression Manager, Component Manager or
graphics-importer support.

**Why it is a real era gap.** Apple's QuickTime 1.0 (1991) ran on colour QuickDraw Macs
with System 6.0.7/7.0 and comprised the Movie Toolbox, Component Manager and Image
Compression Manager. System 7-era games and multimedia titles use it for cutscenes,
compressed stills and audio/video playback, and also for loading JPEG/PICT and other
imported images through graphics importers.

**Minimum scope.** A playback-focused subset: EnterMovies, movie opening/creation from
files, SetMovieGWorld, GetMovieBox, StartMovie, periodic MoviesTask, completion tests,
DisposeMovie, image decompression for the common codecs (Animation, Cinepak, Photo-JPEG/
JPEG, and the common audio encodings), plus graphics importer entry points for still images.
Recording/editing and the full component ecosystem can wait. Timing must use the virtual
clock so saved-frame tests remain deterministic.

**Priority.** Below core graphics and networking because it blocks media-heavy titles rather
than every title, but above Game Sprockets and the 3D stacks.

### 8. Direct device connectivity: ADB input, SCSI/CD-ROM and MIDI — P2

**What exists.** Mouse and keyboard come through host input mapped to the Event Manager;
there is no ADB Manager, InputSprocket, SCSI Manager, CD-ROM driver or MIDI layer.

**What is missing.**

- **ADB Manager / joystick input**: direct ADB calls used by some games and utilities, and
  gamepad/joystick mapping; the Event Manager does not provide axes or extra buttons.
- **SCSI Manager / CD-ROM / Red Book audio**: games that stream CD audio or read CD data
  through SCSI/CD-ROM drivers have no device path; the runtime's file model is host
  directories. A host CD-image/audio mount behind plat_* would cover most titles.
- **MIDI**: usually reached through the Serial Driver (item 4); MIDI Manager wrappers can
  follow if any target title requires them.

**Priority.** P2: important for specific peripherals/titles, not a universal graphics or
network dependency.

### 9. Game Sprockets: DrawSprocket, InputSprocket, NetSprocket, SoundSprocket — P2/P3

**What exists.** Nothing.

**What it is.** Apple's game APIs: DrawSprocket for display-mode selection, page flipping
and blitting; InputSprocket for controller/input mapping; NetSprocket for client/server
messaging over Open Transport (Apple documents AppleTalk or TCP/IP network support);
SoundSprocket for sound prioritisation. Apple's later sample requires PowerPC and System
8.1+, so this is a late-era target rather than a Centris-launch requirement.

**Priority.** Implement as adapters once the display (item 2), input/device (item 4/8) and
network (items 5/6) layers exist. A NetSprocket shim over the Open Transport backend is
likely the highest-value part for late PowerPC multiplayer titles; DrawSprocket follows the
display model.

### 10. Later 3D and object graphics stacks: QuickDraw GX, QuickDraw 3D, RAVE, OpenGL — P3 (defer)

**What exists.** Nothing.

**What they are.**

- **QuickDraw GX** (System 7.5-era object graphics, typography and printing): Apple later
  reduced it to a GXGraphics extension and dropped GX printing in Mac OS 8. It is a large
  parallel graphics model, so defer it unless a target title requires it.
- **QuickDraw 3D** (1.0 appears in Mac OS 7.6-era documentation), **RAVE** (3D renderer
  abstraction) and **OpenGL** on Mac: later-1990s or post-System-7 technologies relative to
  the Centris timeframe; only worth library work if a concrete target requires them.

**Recommendation.** Defer these; use game-specific hooks or a small title-specific layer
first if a title demands one, and only design a library implementation once several titles
need the same API.

### 11. Adjacent runtime gaps that will become the next blockers — P1/P2

Not the focus of this review, but they will stop titles once graphics/networking are fixed:

- **Missing standard traps and alerts.** 68k Alert, StopAlert, NoteAlert, CautionAlert,
  GetNewMBar, GetString, InitResources, TECut and others are in centris/traps.py but
  unregistered; centris/traps.py is also incomplete for AppleTalk/network/QuickTime names,
  which limits survey diagnostics.
- **File Manager breadth.** Only data forks and host-directory-backed files exist. FSDispatch
  covers range locks, file IDs and PBCatSearch, but not the server calls; high-level SetFPos/GetFPos,
  Rename, OpenRF, HOpen/HCreate/HDelete (missing on 68k), volume mounting/unmounting, and
  resource-fork writes are absent or partial.
- **Sound Manager breadth.** Sampled 'snd ' playback, `bufferCmd` and `SndPlayDoubleBuffer` (mixed
  down to 8-bit mono) work, but playback from a file, AIFF/MACE and many channel commands are absent
  (runtime/sound.c).
- **AppleEvents and printing** are effectively stubs (runtime/ppc_custom.c). 68k programs can set up
  print records, but every print dialog comes back cancelled (`t_PrGlue` in runtime/misc.c).
- **Recompiler edge cases.** MPW far-model 32-bit code segments and the 68k floating-point
  instruction set are now decoded, but floating-point exception state is approximate and the
  Symantec/THINK far-model variant is still rejected explicitly.

## Suggested implementation order

1. **QuickDraw/GWorld coverage + PPC parity + Gestalt fixes** (and expand trap/import test
   coverage so missing calls are visible in survey before runtime).
2. **Display model and timing/callback foundation** (items 2 and 3 should be designed
   together; item 3 is required by every asynchronous API).
3. **Device Manager + Serial Driver** (item 4), then **AppleTalk** (item 5) over the same
   callback/transport foundation.
4. **Host socket layer + MacTCP/Open Transport** (item 6), choosing which public API comes
   first based on whether early 68k or late PowerPC titles dominate the target list.
5. **QuickTime playback subset** (item 7), then **ADB/SCSI/MIDI** (item 8) and game-specific
   hooks/adapters; Game Sprockets (item 9) only after its foundations.
6. **QuickDraw GX/3D/RAVE/OpenGL** (item 10) deferred until a concrete title forces it.

Architecture constraints to preserve: every host service goes through plat_*; headless
tests must use virtual time and deterministic virtual transports/peers; PPC shared-library
calls need native wrappers rather than trap bridges; and program-specific behavior stays in
hooks, not in runtime/.

## Sources

- Apple, Inside Macintosh: Imaging With QuickDraw — Summary of QuickDraw Drawing:
  https://developer.apple.com/library/archive/documentation/mac/QuickDraw/QuickDraw-196.html
- Summary of Color QuickDraw:
  https://developer.apple.com/library/archive/documentation/mac/QuickDraw/QuickDraw-269.html
- Offscreen Graphics Worlds Reference:
  https://developer.apple.com/library/archive/documentation/mac/QuickDraw/QuickDraw-310.html
- Pictures reference:
  https://developer.apple.com/library/archive/documentation/mac/QuickDraw/QuickDraw-368.html
- Using Pictures:
  https://developer.apple.com/library/archive/documentation/mac/QuickDraw/QuickDraw-334.html
- Apple, Inside Macintosh: Devices — Device Manager:
  https://developer.apple.com/library/archive/documentation/mac/Devices/Devices-13.html
- Using the Serial Driver:
  https://developer.apple.com/library/archive/documentation/mac/Devices/Devices-315.html
- Serial Driver PDF:
  https://developer.apple.com/library/archive/documentation/mac/pdf/Devices/Serial_Driver.pdf
- Apple, Inside Macintosh: Networking — Introduction to AppleTalk:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-15.html
- Opening and Closing Drivers (.MPP/.XPP/.ATP):
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-54.html
- NBP:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-61.html
- ADSP:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-99.html
- Using ADSP:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-110.html
- ATP:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-144.html
- ATP summary:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-178.html
- DDP:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-186.html
- ASPOpenSession:
  https://developer.apple.com/library/archive/documentation/mac/Networking/Networking-211.html
- Apple, Inside Macintosh: Networking With Open Transport:
  https://developer.apple.com/library/archive/documentation/mac/NetworkingOT/NetworkingOpenTransport.pdf
- Apple Technical Note TN1017, System 7.5 Update 2.0; System 7.5.3:
  https://developer.apple.com/library/archive/technotes/tn/tn1017.html
- Apple sample code, TCPSend.c:
  https://developer.apple.com/library/archive/samplecode/TCP/Listings/TCPSend_c.html
- Apple, QuickTime 1.0: "You Oughta Be in Pictures":
  https://developer.apple.com/library/archive/technotes/tn2140/tn2140_QuickTimeDevelop7Article.pdf
- Apple Technical Note TN1176, Mac OS 9:
  https://developer.apple.com/library/archive/technotes/tn/tn1176.html
- SprocketInvaders sample:
  https://developer.apple.com/library/archive/samplecode/SprocketInvadersOld/index.html
- Apple Technical Note TN1090, Mac OS 7.6:
  https://developer.apple.com/library/archive/technotes/tn/tn1090.html
- Apple Technical Note TN1101, Using The GXGraphics Extension:
  https://developer.apple.com/library/archive/technotes/tn/tn1101.html
