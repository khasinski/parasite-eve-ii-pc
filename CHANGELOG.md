# Changelog

## 0.4.1

- Fix a crash when opening P.Energy on 64-bit systems. Switching from a text prompt to an ability now replaces the entire previous address (#20).
- Keep moving in the same direction when the camera changes in screen-relative mode. Release the direction or steer to follow the new camera. The new **Controls → Field movement → Screen + run** option skips the normal blend into running. Hold the run/walk button to walk. Original tank controls remain the default (#18).
- Choose **Mods → HD install folder** to put both the download and installed HD pack on another drive. Existing files stay in place until you move or remove them (#21).
- Keep lights and models out of black side bars when a room has no widescreen artwork. For the MIST parking view with the misaligned trunk and incorrect first-aid markings in HD pack 0.1.0, use the original background and foreground together. Updated artwork for the same view will load normally (#19).
- Preserve thin, front-facing triangles and quads that round to zero area at native resolution when geometry correction is enabled above 1×. Thanks to GUMMIBRI (#13).

## 0.4.0

- HD backgrounds in the regular release: **Esc → Mods → Download / update HD pack** downloads, checks and activates the optional work-in-progress widescreen background pack (backgrounds plus foreground and movie overlays), with cancellation and verification of installed files. A pack extracted by hand can be chosen under **Mods → Background pack**. Use **Widescreen (16:9)** and **Picture detail 2×** or higher.
- Fix characters and other models vanishing in widescreen when they stood in the left half of the screen (#11): the off-screen check assumed the screen started at x = 0, while the game draws around a centred origin.
- Fix a crash when discarding an item attached to the armor (#10).
- Optional screen-relative field movement (**Controls → Field movement**): Aya walks toward the pressed direction or the left stick as seen by the current camera. The original tank controls stay the default. Contributed by GUMMIBRI (#14).
- Keep compressed (LZSS) disc data inside its destination when the input resumes across reads (#12, GUMMIBRI).

## 0.3.9

- Fix story events that stopped working after loading a save without restarting the game: the Akropolis SWAT officer skipped "Freeze!" and the cafeteria key, and No. 9 did not jump down in Dryfield. The PS1 reloads every stage and room overlay from the disc after a reset; the port's overlays stay in memory, so their state now returns to its initial values on each return to the title.
- Widescreen: models the game parks just off its 4:3 screen, such as Kyle beside the MIST shooting gallery, are no longer drawn on the side bars. A model that reaches into the original screen is still drawn whole.
- Fix models disappearing or turning dark during screen-wave and capture effects with the GPU renderer, such as No. 9 vanishing while he laughs after the Dryfield fight: the effect sampled the frame before the models drawn ahead of it had reached the texture it reads.

## 0.3.8

- Fix saving preferences on Windows: after the first save every later one failed with "Could not save preferences." because Windows cannot rename over an existing file. Choosing a BIN again when its generated CUE already existed failed the same way.
- Fix a use-after-free in the AS12 and gunblade muzzle sparks when effects pause right after a shot, a double free when a dying model task is killed again, a scene exit that could walk freed actors forever, and a scene decode buffer leaked on every room change.
- Crash reports: write the report, the log tail and the marker before looking up symbols (which can block on the loader lock), let a second crashing thread wait for the first report instead of cutting it off, and stop the Windows stack walk at the thread's stack.
- Reject damaged or edited data instead of reading past tables: grid tables whose disc addresses leave their cells, task banks past the table, negative demo scenes, and save previews with unknown modes or save points. The save editor no longer puts key-item ids into carried item rows.
- PsyZ: overlapping VRAM moves no longer copy a texture onto itself (undefined on Vulkan and Direct3D 12), the audio lock no longer releases a mutex it never took, and corrupted packet lengths and out-of-range OpenGL image transfers are dropped. Report menu frames that overrun their primitive arena in the log.
- Fix the log redirect leaving descriptor 2 free for the next opened file when the log cannot be created, and the widescreen fallback rebuilding a 16 MB atlas every frame after a failed upload.
- Tell item-menu prompt text from item and ability ids by the whole 64-bit pointer: about one text address in 65,536 has low bits that look like an id, and the prompt then showed the wrong description or none. Menus that read a key item (row ids 0xC0 and up) through the ordinary item table now read the key-item table, as the PS1 layout did, instead of past the array.
- Stop compressed disc data at the end of its destination, folder lists at the end of the 50-entry table, and file lists at the end of their sector; report task arguments that would lose their upper 32 bits.
- PsyZ: movie audio (XA) reads each sector at its own position instead of wherever the video reader left the shared file, `CdRead` honours the track's offset in the image, GPU fills are clipped to VRAM before the high-resolution copy, and a hot SPU reset no longer puts 512 KB on the stack.

## 0.3.7

- Fix frozen afterimages in camera effects that blend the previous frame (the cafeteria boss death, No.9's helipad scenes): the GPU renderer now sets the PS1 mask bit, so damage readout boxes no longer stay on screen without their digits and models no longer smear over captions. Reproduced on the hidden-Metal renderer with a deterministic route, including the cafeteria boss's transformation (jagged shards along the creature); the helipad caption and Rupert screenshots match the same pattern but those exact scenes were not reached. The OpenGL renderer now stores the real mask bit and supports the same mode.
- Fix the inventory panel flickering through the scene on GPU renderers: the attachment list and its Exchange/Load/Discard menu, hidden behind the item list with an empty draw area, drew without a background on every other frame.
- Write a crash report (`parasite-eve-ii-crash-<start time>.log`, plus a minidump on Windows) next to the log when the game crashes: version, system, fault, location, disc, frame counters, backtrace and the end of the log. The next start names the report. Windows and Linux crash handling has not been run on a real crash yet.
- Save editor: show items, key items, weapons and ammo, location, play time, mode, story chapter, Parasite Energy, visited rooms and named game flags by name; add and remove items and key items by name. Fix GUI EXP/BP edits not reaching the player record the game loads.
- Fix out-of-bounds reads and a use-after-free in rooms of Dryfield, the Shelter, Neo Ark and the Akropolis (animation-bank copies, view-effect and lamp tables, reload debris, companion scripts, Glutton models), found by starting a game at every warp under AddressSanitizer.
- Reject development start/warp locations outside the area's tables instead of crashing; make recorded input replays deterministic by default.

## 0.3.6

- Prevent off-camera targeting reticles from wrapping across the GPU's signed coordinate boundary and stretching their green/yellow texture across the screen. Reproduced in the first Akropolis SWAT encounter; target lock and off-screen attacks remain enabled.
- Add regression coverage for saturated projections, both coordinate axes, small/large reticles, off-screen lock retention and scratch-stack balance.

## 0.3.5

- Prevent task callbacks and child teardown from accessing freed actors or skipping live tasks during scene changes.
- Reserve the Desert Chaser's player release-animation slot explicitly instead of writing beyond the catch-animation banks.
- Use native host allocations for the game heap, with independent allocation lifetimes and sanitizer coverage.
- Validate disc read bounds and cache missing asset packages only until the next disc mount.
- Make signed fixed-point shifts and shooting-gallery timer checks explicit across host compilers.
- Preserve full 64-bit addresses in the Windows `uintptr` alias used by memory and sound-heap checks.
- Preserve the selected picture-detail scale when startup saves preferences before the renderer applies its pending resolution.
- Make the save editor's “Save changes to card” button more visible with a contrasting blue fill, white bold label and larger hit area.
- Verify Windows x64 builds, portable regressions and hidden Direct3D 12 gameplay captures. The tester's actor/background mismatch and green/yellow combat artifacts remain under investigation; no fix for those two reports is claimed.

## 0.3.4

- Fix malformed native GPU packets in room and actor variants that caused stretched models, giant triangles and green combat-overlay artifacts. Correct fixed-size inventory meter sprites.
- Fix incorrect backgrounds during Rupert and No. 9 scenes: rebuild newly allocated VLC tables, preserve compressed scene data across camera-buffer reservations and reject empty image-cache entries.
- Fix shooting-gallery target ownership so spawning another mount preserves existing targets; make course timer expiry, negative reticle coordinates and collision pushback safe on host compilers.
- Start the native SPU mixer before loading sound banks, including when the intro is skipped. Later CD-audio initialization no longer erases early weapon/menu samples.
- Fix OpenGL game/settings linkage, restore the game context after closing settings and correct the Windows OpenGL library name. Add hidden OpenGL replay support and Linux OpenGL CI coverage.
- Reject experimental background atlases with mismatched native reference pixels, alpha or gutters. Generated widescreen artwork is not included.
- Expand the host suite to 56 tests and the portable Windows subset to 20, including audio startup and shooting-gallery ownership regressions.

## 0.3.3

- Fix the crash when leaving the inventory after equipping an M4A1. Restore the real resident rifle animation bank and model; apply the same fix to the MP5 family.
- Fix saving standalone raw and MCS files in the save editor. BP and EXP edits now update the player record restored by the game, as well as the save preview. Add headless editor persistence regressions.
- Keep native backgrounds and menus at their intended proportions in widescreen mode, improve resolution preference handling, and extend portable renderer and host regression coverage.

## 0.3.2

- Fix saving and loading on Windows: every save failed with "Failed to access MEMORY CARD." because the Windows C runtime headers changed the memory-card open modes the game passes, so the port refused to open a save for writing and treated reads as writes. macOS and Linux were not affected.

## 0.3.1

- Fix saving on every platform: about one save in ten failed with "Failed to access MEMORY CARD." because the game's random save name can contain ':', which the port rejected (Windows does not allow it in file names). Such names are now stored with '!' on disk. Memory-card errors are written to the log, and on Windows a save that an antivirus scan holds up is retried.

## 0.3

- Report start-up and disc errors instead of exiting silently: a window explains what is wrong with the chosen image (missing BIN, wrong game or region, ISO instead of CUE/BIN, damaged image) and the log is written to `parasite-eve-ii.log` in the preferences folder when the game is not started from a terminal (`PE2_LOG=<file>` chooses another file). CUE sheets with a byte-order mark, lower-case keywords, unquoted names or Windows paths are accepted, and a raw BIN chosen by a Windows path keeps that path.
- Fix scene reloads after the Aya double, growth-room companion reactions, missing scene buffers before asynchronous playback, scene timing before audio pacing, streamed water packets and motel balcony light shafts.
- Fix host integer widths for projected shadows, water and lighting effects, held objects, Bezier model coordinates and collision rebuilds. Fix room-light endpoint arrays that relied on separate objects being adjacent in memory.
- Fix texture fields and PGXP packet ownership in screen-coordinate writes, Controls labels that did not match their key bindings, empty numeric preferences and incomplete memory-card listings (contributed by GUMMIBRI).
- Remove the UBSan and static-analyzer findings on the default scene (signed shifts, out-of-table reads the PS1 layout tolerated, null area resources).
- HD backgrounds and widescreen are still in development and are off in release builds; the game draws the original backgrounds in 4:3. They can be built with `-DPE2_HD_BACKGROUNDS=ON`.
- Expand host regression coverage to 53 tests and the portable Windows subset to 16, which now also builds and runs on Windows in CI. Native Windows/D3D12 and physical-PC GPU behavior remain unverified.

## 0.2

- Fix room callback bindings and scripted movement that could block story progression in Dryfield and the Shelter.
- Fix a Windows Clang optimization that could read null records from the COFF asset registry.
- Preserve loaded model fixups and runtime state when mounting or swapping discs.
- Fix streaming movie ring-buffer wraparound and backpressure in PsyZ.
- Correct host GTE arithmetic, 15-bit SDK random draws, model lighting and screen effects; enlarge the native primitive arena for long caption pages.
- Expand host regression coverage to 41 tests; release builds run the full suite on macOS and both Linux architectures, plus portable regressions on Windows.
- Native gameplay and memory-card save/reload have been exercised through Dryfield and into the Shelter Laboratory on macOS. Later story progression and full gameplay on Linux/Windows remain unverified.

## 0.1

- First public preview of the native PC port of *Parasite Eve II* (USA). It reads your own North American CUE/BIN images of both discs when it starts; no game data is included.
- Boots from the disc image: opening movie, title screen and New Game, then the Akropolis up to the helicopter landing pad (including the No. 9 fight) and the Mist shooting gallery. Every stage (Dryfield, Dryfield by night, the mine, the Shelter / Neo Ark) is linked and every one of the 166 real areas loads and renders without a crash (`PE2_START_LOCATION`, `PE2_WARP`; checked by warping into each); MIST_R21 (area 21) is the game's empty debug room: it has no per-area tables, so only its own room task runs. The ending credits relocate and run on the host and shared model sources (Glutton, Eve, Flint, Kyle) are bound; no area hits a skip path any more. Only the Akropolis has been played through.
- Added a host menu (**Esc**): **Graphics** (picture detail, aspect ratio, dithering, geometry correction, fullscreen, antialiasing, model filtering, smooth lighting), **Controls** (keyboard remapping), **Audio** (volume) and **Discs** (choose the images, swap to disc 2 when the game asks). Settings are saved.
- Game data is loaded from the discs at start (models, animations, room collision, fonts and the tables converted from the original program) instead of being compiled in.
- The disc images are validated on selection: wrong region, wrong disc or a missing BIN is reported with what to fix.
- Builds with CMake and a C compiler; no extraction tools are needed. Host tests (37, plus the save editor's) run on macOS and Linux in CI.
- Added a save editor (`Parasite Eve II Save Editor.app`, GUI and CLI; `save-editor/` in the source): edits a save's character, items, weapons, Parasite Energy and progression and keeps its checksums valid. It follows the layout in the decompilation but has not been tried on a retail save yet: work on a copy.
- Known limits: audio, movies and saves are incomplete; tested on macOS (Apple silicon) only; the story after the Akropolis landing pad is unverified.
