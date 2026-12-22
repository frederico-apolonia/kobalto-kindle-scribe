# Kobalto on the Kindle Scribe

Kobalto is a fork of [Kobalt by Nico Verbruggen](https://github.com/nicoverbruggen/kobalt). Code paths, the binary, install folders and `KOBALT_*` variables keep their original names, so upstream changes merge cleanly.

An unofficial standalone port of the Kobalt reader to a jailbroken Kindle Scribe. It was built and verified on a Scribe (2022, Bellatrix3 / MediaTek, ARMv7 hard-float, glibc 2.35) running firmware 5.18.6. Other Kindles are untested. Kobalto installs beside KOReader, never replaces or patches it, and does not depend on it.

The port is its own platform under `platforms/kindle/`. It reuses the shared reader, library and interface code and adds the pieces a Kindle needs: a display and input plugin, a launcher that takes the screen from the Amazon UI and always gives it back, a front-light and battery adapter and a sleep screen. The reader, library, keyboard and build rules are upstream's: this host sits on `src/hosts/shared` and `cmake/reader_device.cmake`, as the other hosts do.

## What works

- The Kobalto library (home, list and cover grid, search, sort, folders) and the reader with all of its settings.
- Touch and the Wacom pen. The pen taps, turns pages, drags and selects text like a finger. Palm contacts are cancelled.
- Automatic rotation between the two portrait orientations. The Amazon UI turns the framebuffer to follow the device (`/sys/class/graphics/fb0/rotate`: 3 with the device upright, 1 upside down) and the display turns with it, but the touch panel does not. Kobalto flips its picture when the device's pose and that rotation call for it, and flips touch exactly when the device is upside down, so it starts right whichever way the Amazon UI was turned when it was opened.
- Front light brightness and warmth, in the reader and on the library's Settings page.
- Battery percentage and charging state, in the reader's menu, in the header and footer fields and in the library's header, next to the clock.
- A Settings page in the library (More > Settings) with the front light, dark mode and the sleep screen choices, so none of them needs a book to be open.
- An on-screen keyboard for the library search and the in-book search: upstream's widget keyboard (`ui::makeWidgetKeyboard`), with letters, symbols and accented letters.
- A sleep screen (book cover, or the dimmed page, with progress and battery) that stays on the panel while the device sleeps. Plugging the charger in or out while it sleeps redraws its status tile (Charging, the level, or Charged).
- Images are sized like KOReader's: CSS lengths use 160 ppi (`KOBALT_KINDLE_CSS_DPI`).
- HTTPS. Qt links OpenSSL 3.5 and trusts the Kindle's own CA bundle (`/etc/ssl/certs/ca-certificates.crt`). A fetch of `github.com`, `example.com` and `letsencrypt.org` succeeds. The KOReader sync client builds with TLS; it has not been tried against a sync server.
- Starting from the Library (a script entry with a cover), and exiting back to the Amazon UI.

Not available yet, or not supported: dictionary downloads (the shared download manager is in place and TLS works, but it has not been tried on the device), the browser, page-turn animations, library folder picking (Kobalto reads one folder), and any Kindle other than the Scribe 2022.

## How it fits together

| Piece | Where | Role |
| --- | --- | --- |
| `kobalt` | `platforms/kindle/*.cpp` | The application: window, library, reader, host services. |
| `libqkindlefb.so` | `platforms/kindle/display/` | A Qt QPA plugin (platform `kindlefb`). Draws the window into the framebuffer through FBInk, decodes the touch, pen and accelerometer devices, and pauses output while the device sleeps. |
| `fbguard` | `platforms/kindle/display/fbguard.c` | Saves the framebuffer before Kobalto starts and puts it back when it ends. |
| `kobalt.sh` | `platforms/kindle/package/` | The launcher. See [Takeover and recovery](#takeover-and-recovery). |
| `library-entry.sh` | `platforms/kindle/package/` | The Library script entry, installed as `Kobalto.sh`. |

Host services (`services.cpp`) supply the clock, battery, light, dictionaries, presentation and sleep screen that the shared reader asks of its host. `sleep_screen.cpp` holds the picture the panel keeps while the device sleeps; for the library it is built by upstream's `shell::librarySleepFrame` (the last opened book, in the chosen design). `display.cpp` answers the shared refresh requests (a clean redraw marks the window for the plugin). `lifecycle.cpp` listens to powerd (`lipc-wait-event`) for sleep and wake. `light_device.cpp` drives the front light through powerd.

Platform differences from the other targets are kept to hooks the shared code already offers, plus these edits to upstream-owned files (keep them small, so the next reorganisation stays cheap):

- `LibraryView::setStatus` (clock and battery in the header) and `LibraryView::setHostSettings` (a Settings page for the front light and host options, opened from the More menu), reached through `StartScreen::setLibraryHook`, which runs on every library view that is built.
- A separate density for CSS lengths: `cssPpi` and `renderPpi()` in `support/reading_density.h`, used by the Blaze adapter (`engine_document.cpp`).
- `sleep::maxSleepPixels` in `render/sleep_paint.h`: the largest screen the sleep screens handle. The default is 4 MiB of pixels; this host raises it to 6 MiB for the Scribe's 4.6 million.

Upstream's own Exit row (`LibraryView::exitApp`) and fixed book folder (a Rescan row instead of the folder pickers) replace what this port once added.

This host is built by `platforms/kindle/CMakeLists.txt`, a small project of its own that includes `cmake/reader_device.cmake`. It builds with the fork's Qt (below), not upstream's pinned kobuild SDK, and does not use upstream's Kindle host in `src/hosts/kindle/`, which targets other models and finger touch only.

## Building

The Kindle SDK is prepared once, outside the application build, like the Kobo SDKs. It takes about an hour on Apple Silicon and 2.5 GB of disk. Everything cross-compiles natively in an arm64 Ubuntu 22.04 container, with Ubuntu's `arm-linux-gnueabihf` GCC against the koxtoolchain `kindlehf` sysroot, which avoids emulating x86.

Inputs (paths are yours to choose):

| Variable | What it is |
| --- | --- |
| `KINDLE_SYSROOT` | The sysroot of the koxtoolchain `kindlehf` release (2026.08 was used): `.../arm-kindlehf-linux-gnueabihf/arm-kindlehf-linux-gnueabihf/sysroot`. |
| `KINDLE_QT` | An empty directory that `sdk/build-qt.sh` fills with `host/` and `install/`. Qt 6.11.3 (the `qtbase` checkout used is `5a1194b2d368e2d72c230205c464b04a2f23eccd`). |
| `KINDLE_QTSENSORS` | Install prefix of `qtsensors` 6.11.3, built against that Qt with the same toolchain file and `QT_HOST_PATH=$KINDLE_QT/host`. The reader's orientation code includes `QOrientationSensor`. |
| `KINDLE_OPENSSL` | OpenSSL 3.5 (an LTS release; 3.5.9 was used) cross-built for the Kindle by `sdk/build-openssl.sh`, installed into this empty directory. Qt links it for TLS. |
| `KINDLE_SYSROOT_LIBS` | An empty directory that step 6 fills with a copy of `KINDLE_SYSROOT` plus zlib and libpng as static libraries. The Kobalto build uses this one as its sysroot. |
| `KINDLE_FBINK` | A FBInk tree with `Release/libfbink.a` built for the Kindle (revision `13872c0` was used). |

1. Build the builder image: `docker build --platform linux/arm64 -f platforms/kindle/sdk/builder.Dockerfile -t kobalt-kindle-builder platforms/kindle/sdk`. The next steps run in it.
2. Build OpenSSL from an unpacked source tree, which installs into the empty `KINDLE_OPENSSL` directory:

   ```sh
   KINDLE_SYSROOT=... KINDLE_OPENSSL_SRC=.../openssl-3.5.9 KINDLE_OPENSSL=... platforms/kindle/sdk/build-openssl.sh
   ```

   Its default certificate store is `/etc/ssl`, where the Kindle keeps its own CA bundle, so no certificates ship with Kobalto.
3. Build Qt. `sdk/build-qt.sh` expects the Qt source at `/src`, the output at `/build`, OpenSSL at `/ossl`, the toolchain file at `/toolchain.cmake` and the sysroot at `/kindle-sysroot`:

   ```sh
   docker run --rm --platform linux/arm64 -e JOBS=4 \
     -v $QTSRC:/src:ro -v $KINDLE_QT:/build -v $KINDLE_OPENSSL:/ossl:ro \
     -v $PWD/platforms/kindle/sdk/toolchain.cmake:/toolchain.cmake:ro \
     -v $PWD/platforms/kindle/sdk/build-qt.sh:/build-qt.sh:ro \
     -v $KINDLE_SYSROOT:/kindle-sysroot:ro \
     kobalt-kindle-builder /build-qt.sh
   ```

   Accessibility must stay on (`-DFEATURE_accessibility=ON`): the shared controls set accessible names. Qt links OpenSSL (`FEATURE_openssl_linked`) and builds its TLS backend as a plugin, `plugins/tls/libqopensslbackend.so`. Re-running the script over an older build without OpenSSL works: it clears Qt's cached OpenSSL test results. Only the `offscreen` and `minimal` QPA plugins are built; the Kindle uses `kindlefb`.
4. Build `qtsensors` into `KINDLE_QTSENSORS`.
5. Build FBInk's static library for the Kindle:

   ```sh
   docker run --rm --platform linux/arm64 -v $KINDLE_FBINK:/src -v $KINDLE_SYSROOT:/kindle-sysroot:ro -w /src \
     kobalt-kindle-builder \
     make -j4 staticlib KINDLE=true MINIMAL=true CROSS_TC=/usr/bin/arm-linux-gnueabihf \
     CFLAGS='--sysroot=/kindle-sysroot -O2 -pipe -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb'
   ```

   FBInk is GPLv3. It is linked into `libqkindlefb.so` and `fbguard` only, and is not vendored in this repository. A binary distribution of those two files is therefore subject to the GPL.
6. Add zlib and libpng to a copy of the sysroot. The Kindle toolchain ships neither (Qt keeps its own copies private), while the Kobo SDK ships both, and the shared dependency build expects to find them with `find_package(PNG)` and `-lz`. The versions are the ones `dependencies/manifest.json` pins (zlib 1.3.1, libpng 1.6.59); Blaze and the other libraries use the zlib of this sysroot and the libpng bundled in the fork's Qt. The toolchain's own sysroot stays untouched:

   ```sh
   KINDLE_SYSROOT=... KINDLE_SYSROOT_LIBS=... KINDLE_ZLIB_SRC=.../zlib-1.3.1 KINDLE_PNG_SRC=.../libpng-1.6.59 \
     platforms/kindle/sdk/build-sysroot-libs.sh
   ```
7. Build Kobalto, from the repository root, with the sysroot copy as `KINDLE_SYSROOT`:

   ```sh
   KINDLE_SYSROOT=$KINDLE_SYSROOT_LIBS KINDLE_QT=... KINDLE_QTSENSORS=... KINDLE_FBINK=... platforms/kindle/sdk/build.sh
   ```

   The container has no Git, so `sdk/build.sh` passes the commit, the build number and the version (`v<target>-nightly.<first-parent count>`) in, and sets `KOBALT_CONTAINER_BUILD_ORIGIN=other` so the build needs no `.env` file. The shared dependency set (Blaze, FreeType and the rest) is built once into `build/dependency-cache/`, keyed by the compiler and SDK, so later builds reuse it; the first run downloads and verifies the sources listed in `dependencies/manifest.json`. The result is `build/kindle/package/`: `kobalt`, `assets/`, `plugins/platforms/libqkindlefb.so`, `fbguard`, `kobalt.sh` and `library-entry.sh`.

   On Docker Desktop for Mac, a long build that writes its build tree and the dependency cache to host folders has stalled in the file-sharing layer (the container blocks in the kernel and cannot even be killed until Docker is restarted). Keeping `/out` and `/dependency-cache` on Docker volumes, and copying only `package/` to the host afterwards, avoided it.

   The `kindle` CMake preset in `platforms/kindle/CMakePresets.json` does the same inside an environment that already has the toolchain (`QT_KINDLE_PATH`, `QT_HOST_PATH`, `QT_KINDLE_SENSORS_PATH`, `FBINK_SOURCE`).

The package does not contain Qt or OpenSSL. Copy `lib/` (Qt Core, Gui, Widgets, Network, Sql, Sensors, `libssl.so.3` and `libcrypto.so.3` from `KINDLE_OPENSSL`, plus the GCC `libstdc++` and `libgcc_s` that match the compiler), `plugins/sqldrivers/libqsqlite.so` and `plugins/tls/libqopensslbackend.so` from the Qt install next to it, and add a `qt.conf` that points at them.

## Installing

Install under `/mnt/us/kobalt` (user storage, so it survives firmware updates and is visible over USB):

```
/mnt/us/kobalt/
  kobalt  kobalt.sh  fbguard  qt.conf
  assets/
  lib/
  plugins/platforms/libqkindlefb.so
  plugins/sqldrivers/libqsqlite.so
  plugins/tls/libqopensslbackend.so  (and libqcertonlybackend.so)
```

Make `kobalt`, `kobalt.sh` and `fbguard` executable. Copy `library-entry.sh` to `/mnt/us/documents/Kobalto.sh`. It is a Library script entry with the same header as KOReader's; it appears in the Library as "Kobalto", with a cover. Tap it to start Kobalto.

Books are read from `/mnt/us/books` (the folder the entry passes as `KOBALT_LIBRARY`). KOReader can open the same folder; each reader keeps its own reading positions. Kobalto never modifies a book. Its own data lives in `/mnt/us/kobalt/state` and its log in `/mnt/us/kobalt/kobalt.log`.

`platforms/kindle/deploy.sh` installs a build over SSH into a reading install and a separate development copy (`/mnt/us/kobalt-dev`) and promotes one to the other; its header describes the commands. It refuses to run while a Kobalto is running.

## Takeover and recovery

`kobalt.sh` refuses to start while KOReader runs or another Kobalto holds `/var/tmp/kobalt-display.lock`. It then reads the accelerometer, disables the Amazon pillow overlay, freezes the window manager and the volume daemon (`SIGSTOP`, as KOReader does), snapshots the framebuffer with `fbguard` and runs Kobalto. The Amazon framework keeps running, because powerd ignores the power button while `lab126_gui` is stopped.

On every exit path (normal exit, a crash, `SIGTERM`) the launcher restores the framebuffer, thaws the UI, re-enables pillow, removes the lock and the leftover `/tmp/kobalt-assets-*` folders, and reaps the power-event listeners. A deadman started in its own session watches the launcher and thaws the UI at once if the launcher dies without restoring (for example `SIGKILL`). The launcher reaps any deadman left by an earlier session when it starts. A crash prints a backtrace and the module map to `kobalt.log`.

If the screen is ever stuck on a frozen UI over SSH: `killall -CONT awesome volumd; lipc-set-prop com.lab126.pillow disableEnablePillow enable`.

## Display, input and sleep

- **Display.** Every flush is submitted as a partial update of its damaged region. A clean redraw (page turns marked clean, wake, leaving the sleep screen) is a flashing full refresh. The window sets the property `kindlefb_full_refresh`, which the plugin consumes on its next flush.
- **Touch and pen.** The plugin decodes the touch panel (`pt_mt`), the Wacom digitizer and the accelerometer from `/dev/input`. Touch becomes Qt touch events, which Qt turns into mouse events for the widgets. The pen becomes Qt tablet events and, because the widgets ignore those, also a left-button pointer while the pen touches the glass. Hovering sends nothing, so the panel is not refreshed for a pen that only moves above it.
- **Sleep.** powerd announces sleep with `goingToScreenSaver`. The application builds the sleep image and submits it as one full refresh; the plugin then pauses all output so nothing draws while the device suspends. The application tells the plugin it paints a sleep picture with the `kindlefb_sleep_screen` application property, and marks the frame with the window property `kindlefb_sleep_ready`. Without that frame, the plugin pauses after four seconds. On wake the plugin resumes with a full refresh and the reader redraws its page.
- **Density.** The panel is 300 ppi. `KOBALT_KINDLE_DPI` (default 390) scales the interface and the reading text together; larger is bigger. `KOBALT_KINDLE_CSS_DPI` (default 160) sets how CSS pixel lengths and images in books convert to pixels; lower makes images smaller.

## Configuration

Set these in the environment of `kobalt.sh` (the library entry sets `KOBALT_LIBRARY`).

| Variable | Default | Meaning |
| --- | --- | --- |
| `KOBALT_LIBRARY` | `/mnt/us/documents` | The one folder the library scans. |
| `KOBALT_HOME` | the folder of `kobalt.sh` | Where state (`state/`) and the log live. A copy of the whole folder is a second, independent installation. |
| `KOBALT_KINDLE_DPI` | `390` | Interface and text density, 150 to 600. |
| `KOBALT_KINDLE_CSS_DPI` | `160` | Density for CSS lengths and book images, 48 to 600. |

## Testing without the panel

Nothing below touches the display or the Amazon UI. Run `kobalt` directly with `LD_LIBRARY_PATH`, `QT_QPA_PLATFORM_PLUGIN_PATH`, `QT_PLUGIN_PATH` and `QT_QPA_PLATFORM=kindlefb`, plus:

| Variable | Effect |
| --- | --- |
| `KOBALT_KINDLEFB_DRYRUN=<file>` | The plugin renders into memory and writes the framebuffer image to `<file>` at exit (8 bits per pixel, 1872 byte stride, two screens high). The panel is untouched. |
| `KOBALT_KINDLE_REPLAY=<dir>` | Plays raw `struct input_event` captures (`event1.bin` accelerometer, `event2.bin` pen, `event3.bin` touch) instead of reading `/dev/input`. |
| `KOBALT_KINDLE_OPEN=<epub>` | Opens a book three seconds after start. |
| `KOBALT_KINDLE_EXIT_AFTER=<s>` | Exits after that many seconds. |
| `KOBALT_KINDLE_TYPE=<text>` | Taps the text out on the keyboard, in the library search or, with `KOBALT_KINDLE_OPEN`, the book search. `<shift>`, `<back>`, `<space>`, `<enter>`, `<?123>`, `<abc>`, `<áé>`, `<dismiss>` and `<submit>` name other keys and actions. |
| `KOBALT_KINDLE_CLICK=<ms>:<name>[,<ms>:<name>...]` | Taps the visible button with that object name at each time (a name starting with `*` is clicked even while hidden, such as `*rrSettings` for the reader's toolbar) (for example `libraryMore`, `libraryMoreSettings`, `librarySettingsBack`, `librarySetting_sleep`). |
| `KOBALT_KINDLE_CLOSE=<ms>` | Closes the open book that long after start, as the back button does. |
| `KOBALT_KINDLE_SLEEP=<ms>[,<ms>]` | Runs the sleep path that long after start, and the wake path at the second time. |
| `KOBALT_KINDLE_TLSCHECK=<url>` | Fetches the URL once 1.5 seconds after start, logs the TLS library, the number of trusted CAs, the result and any certificate errors, then exits. |
| `KOBALT_KINDLE_TRACE=1` | Logs touch, mouse and tablet events (each touch with its raw and logical position), and the battery reading. |
| `KOBALT_KINDLE_ACCEL=U\|D` | Forces the start-up orientation (portrait or inverted portrait, relative to the panel) instead of working it out from the accelerometer. |

Run these on the device from a copy in `/tmp` if Kobalto is also running live, because a running executable cannot be replaced. Keep `/tmp` in mind: it is a 64 MB RAM disk shared with the system.

## Things the device taught us

- **The status bar is its own job.** On this firmware `statusbar` is an upstart job. Disabling pillow and freezing the window manager does not stop it: its clock and the charging and battery icons draw over the page, most visibly when the charger is plugged in. The launcher stops it and starts it again on every exit path (KOReader does the same).
- **Wake events.** Only `outOfScreenSaver` means someone woke the device. `wakeupFromSuspend` alone is the kernel resuming briefly (a timer, or the charger being plugged in) and powerd suspends again; treating it as a wake repaints the page and leaves a dimmed page on screen.
- **Charging does not suspend.** A charging device stays awake, so no suspend or resume events arrive when the cable moves. powerd sends `charging` and `notCharging` events for that, and the sleep screen uses them (after a short settle) to redraw its Charging or Charged status tile.
- **Orientation.** The Amazon UI turns the framebuffer (`/sys/class/graphics/fb0/rotate`, 3 with the device upright, 1 upside down) and the scanout turns with it, but the touch panel does not. The picture is flipped from the accelerometer pose and that rotation; touch is flipped from the pose alone. The window manager's own accelerometer reading can disagree with what is on screen, so it is only logged.
- **Deadman per session.** A launcher that starts a timed "thaw the UI" helper per session leaves old helpers behind, and one from an earlier session fires during a later one. The launcher keeps one helper, watching its own process, and reaps stale ones at start.
- **TLS.** Qt's OpenSSL support is a plugin (`plugins/tls/libqopensslbackend.so`) as well as `libssl` and `libcrypto`, and all three must ship. Qt caches its OpenSSL configure-test results, so rebuilding over a build without OpenSSL needs `-UTEST_openssl*`. The Kindle's own CA bundle (`/etc/ssl/certs/ca-certificates.crt`) is found automatically.
- **Small things.** `/tmp` is a 64 MB RAM disk shared with the system, so never test from it with large files. `/mnt/us` is a FUSE view of the user partition: a running executable cannot be replaced there, and `scp` to Dropbear fails on a remote name with a space.

## Known limits

- The first scan of a newly added folder crashed twice during development and could not be reproduced afterwards. A crash now leaves a backtrace in `kobalt.log`.
- One earlier session hung until the device was rebooted. The cause is unknown.
- Suspend with a finger or the pen down, ten consecutive sleep cycles, the cover (hall sensor) event and USB with Kobalto running were not exercised.
- The sleep screen exists only inside a book. With the library open, the screen is left as it is.
- The device's SSH server from KOReader is a passwordless root shell on the local network. Turn it off when not developing.
