# Kobalto on the Kindle Scribe

Kobalto is a fork of [Kobalt by Nico Verbruggen](https://github.com/nicoverbruggen/kobalt). Code paths, the binary, install folders and `KOBALT_*` variables keep their original names, so upstream changes merge cleanly.

An unofficial standalone port of the Kobalt reader to a jailbroken Kindle Scribe. It was built and verified on a Scribe (2022, Bellatrix3 / MediaTek, ARMv7 hard-float, glibc 2.35) running firmware 5.18.6. Other Kindles are untested. Kobalto installs beside KOReader, never replaces or patches it, and does not depend on it.

The host lives in `src/hosts/kindle/`. It reuses the shared reader, library and interface code and adds the pieces a Kindle needs: a display and input plugin, a launcher that takes the screen from the Amazon UI and always gives it back, a front-light, battery and power adapter and a sleep screen. The reader, library, keyboard and build rules are upstream's: this host sits on `src/hosts/shared` and `cmake/reader_device.cmake`.

## What works

- The Kobalto library (home, list and cover grid, search, sort, folders) and the reader with all of its settings.
- Touch and the Wacom pen. The pen taps, turns pages, drags and selects text like a finger. Palm contacts are cancelled.
- Automatic rotation between the two portrait orientations. The Amazon UI turns the framebuffer to follow the device (`/sys/class/graphics/fb0/rotate`: 3 with the device upright, 1 upside down) and the display turns with it, but the touch panel does not. Kobalto flips its picture when the device's pose and that rotation call for it, and flips touch exactly when the device is upside down, so it starts right whichever way the Amazon UI was turned when it was opened.
- Front light brightness and warmth, in the reader and on the library's Settings page.
- Battery percentage and charging state, in the reader's menu, in the header and footer fields and in the library's header, next to the clock.
- A Settings page in the library (More > Settings) with the front light, dark mode and the sleep screen choices, so none of them needs a book to be open.
- An on-screen keyboard for the library search and the in-book search: upstream's widget keyboard (`ui::makeWidgetKeyboard`), with letters, symbols and accented letters.
- A sleep screen (book cover, or the dimmed page, with progress and battery) that stays on the panel while the device sleeps, from a book or from the library. Plugging the charger in or out while it sleeps redraws its status tile (Charging, the level, or Charged).
- Images are sized like KOReader's: CSS lengths use 160 ppi (`KOBALT_KINDLE_CSS_DPI`).
- A periodic screen refresh while reading (Settings > Display > Refresh the screen), and KOSync on sleep and wake.
- Annotation export, to `state/config/exports/`.
- HTTPS. Qt links OpenSSL 3.5 and trusts the Kindle's own CA bundle (`/etc/ssl/certs/ca-certificates.crt`). A fetch of `github.com`, `example.com` and `letsencrypt.org` succeeds. The KOReader sync client builds with TLS; it has not been tried against a sync server.
- Starting from the Library (a script entry with a cover), and exiting back to the Amazon UI.

Not available yet, or not supported: dictionary downloads (the shared download manager is in place and TLS works, but it has not been tried on the device), Amazon dictionaries, Wi-Fi control, Wi-Fi and Bluetooth indicators, the browser, page-turn animations, library folder picking (Kobalto reads one folder), and any Kindle other than the Scribe 2022.

## How it fits together

| Piece | Where | Role |
| --- | --- | --- |
| `kobalt` | `src/hosts/kindle/` | The application: window, library, reader, host services. |
| `libqkindle.so` | `src/hosts/kindle/qpa/` | A Qt QPA plugin (platform `kindle`). Draws the window into the framebuffer through FBInk and decodes the touch, pen and accelerometer devices. |
| `fbguard` | `src/hosts/kindle/fbguard.c` | Saves the framebuffer before Kobalto starts and puts it back when it ends. |
| `kobalt.sh` | `src/hosts/kindle/launcher/launch.sh` | The launcher. See [Takeover and recovery](#takeover-and-recovery). |
| `library-entry.sh` | `src/hosts/kindle/launcher/Kobalt.sh` | The Library script entry, installed as `Kobalto.sh`. |

`window.cpp` holds the library, the reader canvas and the sleep picture (for the library it is built by upstream's `shell::librarySleepFrame`: the last opened book, in the chosen design). `services.cpp` supplies what the shared reader asks of its host. `device.cpp` drives the front light through powerd, reads the battery and is the one listener to powerd's power events (`lipc-wait-event`). `display.cpp` answers the shared refresh requests.

The application talks to the plugin through properties of its window: `kobalt.fullRefresh` asks for a flashing refresh, `kobalt.inputBlocked` cancels and ignores touch and pen, and `qpa/sleep_frame.h` freezes the panel on the sleep picture.

Platform differences from the other targets are kept to hooks the shared code already offers, plus these edits to upstream-owned files (keep them small, so the next reorganisation stays cheap):

- `LibraryView::setStatus` (clock and battery in the header) and `LibraryView::setHostSettings` (a Settings page for the front light and host options, opened from the More menu), reached through `StartScreen::setLibraryHook`, which runs on every library view that is built.
- A separate density for CSS lengths: `cssPpi` and `renderPpi()` in `support/reading_density.h`, used by the Blaze adapter (`engine_document.cpp`).
- `sleep::maxSleepPixels` in `render/sleep_paint.h`: the largest screen the sleep screens handle. The default is 4 MiB of pixels; this host raises it to 6 MiB for the Scribe's 4.6 million.

Upstream's own Exit row (`LibraryView::exitApp`) and fixed book folder (a Rescan row instead of the folder pickers) replace what this port once added.

The build is `cmake/targets/kindle.cmake` with the root `kindle` preset. It uses the fork's Qt (below), not the pinned kobuild SDKs. Upstream Kobalt has its own Kindle host under the same names, for other models and finger touch only; this one replaces it. When merging upstream, keep its other-model files deleted.

## Building

The Kindle SDK is prepared once, outside the application build, like the Kobo SDKs. It takes about an hour on Apple Silicon and 2.5 GB of disk. Everything cross-compiles natively in an arm64 Ubuntu 22.04 container, with Ubuntu's `arm-linux-gnueabihf` GCC against the koxtoolchain `kindlehf` sysroot, which avoids emulating x86.

Inputs (paths are yours to choose):

| Variable | What it is |
| --- | --- |
| `KINDLE_SYSROOT` | The sysroot of the koxtoolchain `kindlehf` release (2026.08 was used): `.../arm-kindlehf-linux-gnueabihf/arm-kindlehf-linux-gnueabihf/sysroot`. |
| `KINDLE_QT` | An empty directory that `cmake/kindle/sdk/build-qt.sh` fills with `host/` and `install/`. Qt 6.11.3 (the `qtbase` checkout used is `5a1194b2d368e2d72c230205c464b04a2f23eccd`). |
| `KINDLE_QTSENSORS` | Install prefix of `qtsensors` 6.11.3, built against that Qt with the same toolchain file and `QT_HOST_PATH=$KINDLE_QT/host`. The reader's orientation code includes `QOrientationSensor`. |
| `KINDLE_OPENSSL` | OpenSSL 3.5 (an LTS release; 3.5.9 was used) cross-built for the Kindle by `cmake/kindle/sdk/build-openssl.sh`, installed into this empty directory. Qt links it for TLS. |
| `KINDLE_SYSROOT_LIBS` | An empty directory that step 6 fills with a copy of `KINDLE_SYSROOT` plus zlib and libpng as static libraries. The Kobalto build uses this one as its sysroot. |
| `KINDLE_FBINK` | A FBInk tree with `Release/libfbink.a` built for the Kindle (revision `13872c0` was used). |

1. Build the builder image: `docker build --platform linux/arm64 -f cmake/kindle/sdk/builder.Dockerfile -t kobalt-kindle-builder cmake/kindle/sdk`. The next steps run in it.
2. Build OpenSSL from an unpacked source tree, which installs into the empty `KINDLE_OPENSSL` directory:

   ```sh
   KINDLE_SYSROOT=... KINDLE_OPENSSL_SRC=.../openssl-3.5.9 KINDLE_OPENSSL=... cmake/kindle/sdk/build-openssl.sh
   ```

   Its default certificate store is `/etc/ssl`, where the Kindle keeps its own CA bundle, so no certificates ship with Kobalto.
3. Build Qt. `cmake/kindle/sdk/build-qt.sh` expects the Qt source at `/src`, the output at `/build`, OpenSSL at `/ossl`, the toolchain file at `/toolchain.cmake` and the sysroot at `/kindle-sysroot`:

   ```sh
   docker run --rm --platform linux/arm64 -e JOBS=4 \
     -v $QTSRC:/src:ro -v $KINDLE_QT:/build -v $KINDLE_OPENSSL:/ossl:ro \
     -v $PWD/cmake/kindle/sdk/toolchain.cmake:/toolchain.cmake:ro \
     -v $PWD/cmake/kindle/sdk/build-qt.sh:/build-qt.sh:ro \
     -v $KINDLE_SYSROOT:/kindle-sysroot:ro \
     kobalt-kindle-builder /build-qt.sh
   ```

   Accessibility must stay on (`-DFEATURE_accessibility=ON`): the shared controls set accessible names. Qt links OpenSSL (`FEATURE_openssl_linked`) and builds its TLS backend as a plugin, `plugins/tls/libqopensslbackend.so`. Re-running the script over an older build without OpenSSL works: it clears Qt's cached OpenSSL test results. Only the `offscreen` and `minimal` QPA plugins are built; the Kindle uses the `kindle` plugin built with Kobalto.
4. Build `qtsensors` into `KINDLE_QTSENSORS`.
5. Build FBInk's static library for the Kindle:

   ```sh
   docker run --rm --platform linux/arm64 -v $KINDLE_FBINK:/src -v $KINDLE_SYSROOT:/kindle-sysroot:ro -w /src \
     kobalt-kindle-builder \
     make -j4 staticlib KINDLE=true MINIMAL=true CROSS_TC=/usr/bin/arm-linux-gnueabihf \
     CFLAGS='--sysroot=/kindle-sysroot -O2 -pipe -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb'
   ```

   FBInk is GPLv3. It is linked into `libqkindle.so` and `fbguard` only, and is not vendored in this repository. A binary distribution of those two files is therefore subject to the GPL.
6. Add zlib and libpng to a copy of the sysroot. The Kindle toolchain ships neither (Qt keeps its own copies private), while the Kobo SDK ships both, and the shared dependency build expects to find them with `find_package(PNG)` and `-lz`. The versions are the ones `dependencies/manifest.json` pins (zlib 1.3.1, libpng 1.6.59); Blaze and the other libraries use the zlib of this sysroot and the libpng bundled in the fork's Qt. The toolchain's own sysroot stays untouched:

   ```sh
   KINDLE_SYSROOT=... KINDLE_SYSROOT_LIBS=... KINDLE_ZLIB_SRC=.../zlib-1.3.1 KINDLE_PNG_SRC=.../libpng-1.6.59 \
     cmake/kindle/sdk/build-sysroot-libs.sh
   ```
7. Build Kobalto, from the repository root, with the sysroot copy as `KINDLE_SYSROOT`:

   ```sh
   KINDLE_SYSROOT=$KINDLE_SYSROOT_LIBS KINDLE_QT=... KINDLE_QTSENSORS=... KINDLE_FBINK=... cmake/kindle/build.sh
   ```

   The container has no Git, so `cmake/kindle/build.sh` passes the commit, the build number and the version (`v<target>-nightly.<first-parent count>`) in, and sets `KOBALT_CONTAINER_BUILD_ORIGIN=other` so the build needs no `.env` file. The shared dependency set (Blaze, FreeType and the rest) is built once into `build/dependency-cache/`, keyed by the compiler and SDK, so later builds reuse it; the first run downloads and verifies the sources listed in `dependencies/manifest.json`. The result is `build/kindle/package/`: `kobalt`, `assets/`, `plugins/platforms/libqkindle.so`, `fbguard`, `kobalt.sh` and `library-entry.sh`.

   On Docker Desktop for Mac, a long build that writes its build tree and the dependency cache to host folders has stalled in the file-sharing layer (the container blocks in the kernel and cannot even be killed until Docker is restarted). Set `KINDLE_OUT` and `KINDLE_DEPENDENCY_CACHE` to Docker volume names to keep both off the file share, then copy `package/` out of the volume.

   The root `kindle` preset does the same inside an environment that already has the toolchain (`KOBALT_KINDLE_QT` for the Kindle Qt install, `KOBALT_KINDLE_QT_HOST`, `KOBALT_KINDLE_QTSENSORS`, `KOBALT_KINDLE_FBINK`). CI runs the [host checks](#host-checks) but does not build the Kindle package.

The package does not contain Qt or OpenSSL. Copy `lib/` (Qt Core, Gui, Widgets, Network, Sql, Sensors, `libssl.so.3` and `libcrypto.so.3` from `KINDLE_OPENSSL`, plus the GCC `libstdc++` and `libgcc_s` that match the compiler), `plugins/sqldrivers/libqsqlite.so` and `plugins/tls/libqopensslbackend.so` from the Qt install next to it, and add a `qt.conf` that points at them.

## Installing

Install under `/mnt/us/kobalt` (user storage, so it survives firmware updates and is visible over USB):

```
/mnt/us/kobalt/
  kobalt  kobalt.sh  fbguard  qt.conf
  assets/
  lib/
  plugins/platforms/libqkindle.so
  plugins/sqldrivers/libqsqlite.so
  plugins/tls/libqopensslbackend.so  (and libqcertonlybackend.so)
```

Make `kobalt`, `kobalt.sh` and `fbguard` executable. Copy `library-entry.sh` to `/mnt/us/documents/Kobalto.sh`. It is a Library script entry with the same header as KOReader's; it appears in the Library as "Kobalto", with a cover. Tap it to start Kobalto.

Books are read from `/mnt/us/books` (the folder the entry passes as `KOBALT_LIBRARY`). KOReader can open the same folder; each reader keeps its own reading positions. Kobalto never modifies a book. Its own data lives in `/mnt/us/kobalt/state` and its log in `/mnt/us/kobalt/kobalt.log`. A launch that finds the log over 1 MiB renames it to `kobalt.log.previous`, replacing the earlier one.

Detailed diagnostics in `state/diagnostics/` are off. Turn them on with Detailed diagnostics on the Debug tab (shown by Debug mode in the system settings), or create `state/diagnostics-enabled` (or set `KOBALT_DIAGNOSTICS=1`) before a launch.

`cmake/kindle/deploy.sh` installs a build over SSH into a reading install and a separate development copy (`/mnt/us/kobalt-dev`) and promotes one to the other; its header describes the commands. It refuses to run while a Kobalto is running.

## Takeover and recovery

`kobalt.sh` refuses to start while KOReader runs or another Kobalto holds `/var/tmp/kobalt-display.lock`. It then reads the accelerometer, disables the Amazon pillow overlay, freezes the window manager and the volume daemon (`SIGSTOP`, as KOReader does), snapshots the framebuffer with `fbguard` and runs Kobalto. The Amazon framework keeps running, because powerd ignores the power button while `lab126_gui` is stopped.

On every exit path (normal exit, a crash, `SIGTERM`) the launcher restores the framebuffer, thaws the UI, re-enables pillow, removes the lock and the leftover `/tmp/kobalt-assets-*` folders, and reaps the power-event listeners. A deadman started in its own session watches the launcher and thaws the UI at once if the launcher dies without restoring (for example `SIGKILL`). The launcher reaps any deadman left by an earlier session when it starts. A crash prints a backtrace and the module map to `kobalt.log`.

If the screen is ever stuck on a frozen UI over SSH: `killall -CONT awesome volumd; lipc-set-prop com.lab126.pillow disableEnablePillow enable`.

## Display, input and sleep

- **Display.** Every flush is submitted as a partial update of its damaged region. A clean redraw (the reader's periodic refresh, opening and closing a book, image cleanups, wake) is a flashing full refresh. The plugin submits it without waiting for the panel, so input is not held up; it waits only for the sleep picture and at exit.
- **Touch and pen.** The plugin decodes the touch panel (`pt_mt`), the Wacom digitizer and the accelerometer from `/dev/input`. Touch becomes Qt touch events, which Qt turns into mouse events for the widgets. The pen becomes Qt tablet events and, because the widgets ignore those, also a left-button pointer while the pen touches the glass. Hovering sends nothing, so the panel is not refreshed for a pen that only moves above it.
- **Front light.** A change is handed to `lipc-set-prop` without waiting. One runs at a time, and a drag sends only the latest level. Exit waits for it, then puts back the levels that were not committed.
- **Sleep.** powerd announces sleep with `goingToScreenSaver`. The application blocks touch and pen, freezes the panel, and runs the reader's sleep path (save, pause, KOSync). It then paints the sleep picture and submits it as one full refresh, after which nothing draws until a change of the picture or wake. With "Page as it is" no picture is painted and the panel keeps the page. On `outOfScreenSaver` the panel is released, the reader wakes and KOSync runs again.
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

Nothing below touches the display or the Amazon UI. Run `kobalt` directly with `LD_LIBRARY_PATH`, `QT_QPA_PLATFORM_PLUGIN_PATH`, `QT_PLUGIN_PATH` and `QT_QPA_PLATFORM=kindle`, plus:

| Variable | Effect |
| --- | --- |
| `KOBALT_KINDLEFB_DRYRUN=<file>` | The plugin renders into memory and writes the framebuffer image to `<file>` at exit (8 bits per pixel, 1872 byte stride, two screens high). The panel is untouched. |
| `KOBALT_KINDLE_REPLAY=<dir>` | Plays raw `struct input_event` captures (`event1.bin` accelerometer, `event2.bin` pen, `event3.bin` touch) instead of reading `/dev/input`. |
| `KOBALT_KINDLE_OPEN=<epub>` | Opens a book three seconds after start. |
| `KOBALT_KINDLE_EXIT_AFTER=<s>` | Exits after that many seconds. |
| `KOBALT_KINDLE_CLICK=<ms>:<name>[,<ms>:<name>...]` | Taps the visible button with that object name at each time (a name starting with `*` is clicked even while hidden, such as `*rrSettings` for the reader's toolbar) (for example `libraryMore`, `libraryMoreSettings`, `librarySettingsBack`, `librarySetting_sleep`). |
| `KOBALT_KINDLE_CLOSE=<ms>` | Closes the open book that long after start, as the back button does. |
| `KOBALT_KINDLE_SLEEP=<ms>[,<ms>]` | Runs the sleep path that long after start, and the wake path at the second time. |
| `KOBALT_KINDLE_LIFECYCLE=1` | Listens to powerd although a dry run or a replay is on. |
| `KOBALT_KINDLE_TLSCHECK=<url>` | Fetches the URL once 1.5 seconds after start, logs the TLS library, the number of trusted CAs, the result and any certificate errors, then exits. |
| `KOBALT_KINDLE_TRACE=1` | Logs touch, mouse and tablet events (each touch with its raw and logical position), the battery reading and every panel flush with its timings. |
| `KOBALT_KINDLE_ACCEL=U\|D` | Forces the start-up orientation (portrait or inverted portrait, relative to the panel) instead of working it out from the accelerometer. |

### Host checks

The application, without the plugin, also builds with the desktop Qt. The checks open, turn, save and reopen a book, sleep and wake, and drive the front light and power events against stand-ins for powerd's tools:

```sh
cmake --preset kindle-native -DCMAKE_PREFIX_PATH="$HOME/Qt/6.11.3/macos"
cmake --build --preset kindle-native
ctest --preset kindle-native
```

They do not exercise the plugin, the panel or the launcher.

CI runs them in the pinned Linux image, which has no Qt Sensors, with `KOBALT_NATIVE_KINDLE=1 bash tools/ci/native-tests.sh`. That configures `-DKOBALT_KINDLE_SENSORS=OFF`; the Kindle host creates no sensor, and the package still links the module.

Run the dry runs above on the device from a copy in `/tmp` if Kobalto is also running live, because a running executable cannot be replaced. Keep `/tmp` in mind: it is a 64 MB RAM disk shared with the system.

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
- The device's SSH server from KOReader is a passwordless root shell on the local network. Turn it off when not developing.
