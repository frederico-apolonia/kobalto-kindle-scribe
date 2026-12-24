# Installation instructions

### Install on Kobo

Install this fork only from its own package: one you build yourself, or one from this repository's CI. Do not install or update it from the original Kobalt's website or releases. They use the same folder (`.adds/kobalt`) and library (`libkobalt.so`), so they replace this fork. If the original has a newer database format than the fork, going back to the fork then moves your reading data into `userdata/backups/` and starts from defaults.

> [!IMPORTANT]
> Back up before you install. Connect the Kobo over USB and copy the whole drive to your computer, including the hidden `.adds` and `.kobo` folders. Do this before every install and update.

#### Choose the package

Read the firmware version on the Kobo under **More → Settings → Device information**. It is also the third comma-separated value in `.kobo/version` on the drive.

| Package | Firmware
|---|---|
| Qt 5 (`qt5`) | 4.38.21908 and later 4.x (tested up to 4.46)
| Qt 6 (`qt6`) | 5.18 and later 5.x, and 6.x (tested up to 6.0.2)

_(*) Due to how software updates work on Kobo OS 6, you may need a future version of [NickelModManager](https://github.com/nicoverbruggen/NickelModManager) to avoid needing to reinstall mods._

#### Get the package

**From CI.** Sign in to GitHub and open the latest successful run of [Build and release](https://github.com/frederico-apolonia/kobalto-kindle-scribe/actions/workflows/ci.yml). CI runs when a pull request is merged into `dev`, on a `v*` tag and on request. Under **Artifacts**, download `kobalt-qt5` or `kobalt-qt6`. The download is a ZIP that holds the installation package, `Kobalt-qt5.zip` or `Kobalt-qt6.zip`, and a JSON file with its commit and SHA-256. Unpack the download once and keep the package inside it zipped. GitHub deletes artifacts after the repository's retention period, 90 days at present.

**Build it yourself.** Follow [Building for Kobo](building.md#kobo), then run `bash cmake/kobo/build.sh qt5` or `qt6`. The package is `build/kobo-qt5/Kobalt-nickel-qt5-diagnostic.zip`, or the same under `kobo-qt6`.

#### Copy it to the Kobo

1. Connect the Kobo over USB.
2. Extract the package into the root of the Kobo drive, over the folders that are there. Keep every file path. The package adds `.adds/kobalt/releases/current/` and the update file in `.kobo`: `KoboRoot.tgz` for Qt 5 or `Kobo.tgz` for Qt 6. Do not unpack the `.tgz`.
   - macOS or Linux: run `unzip -o Kobalt-qt5.zip -d /Volumes/KOBOeReader`, with the name of your package and the path of your Kobo drive.
   - Windows: use **Extract All**, choose the drive root and replace matching files.
   - Do not drag `.adds` onto the drive in Finder and choose **Replace**. That deletes the whole folder, with your Kobalt reading data in `.adds/kobalt/userdata/` and your other mods.
3. Eject the Kobo safely, disconnect USB and let it install the update.

Kobalt creates its support files and installation marker on first startup.

#### Update

Builds of this fork have no update service, so Kobalt offers no updates. To update, back up, then copy the newer package as above.

#### Reinstall after Kobalt stopped loading

If Kobalt had stopped loading and you want to install it again, also after deleting `.adds/kobalt/releases/uninstall`, first delete `.adds/kobalt/.initialized`, and `.adds/.kobalt.initialized` if it is there. Then copy the package as above.

The marker records that Kobalt installed its support files. While `.initialized` is there without `releases/uninstall`, Kobalt takes it as a request to remove itself. A removal that never ran leaves it in place, so the next reinstall removes itself and only the one after that stays.

### Removing Kobalt from Kobo devices

1. Connect your Kobo over USB. Delete only `.adds/kobalt/releases/uninstall`. Older builds use `.adds/kobalt/uninstall`.
2. Eject the Kobo safely and disconnect it. Restart it if it does not restart automatically. During the restart, Kobalt undoes its change to Nickel's library scan settings unless you changed them later. Your books and reading data stay on the drive.
3. If you also want to remove Kobalt's data, reconnect over USB. Back up anything you want to keep, including books in `.adds/kobalt/books/`. Delete `.adds/kobalt/` and eject the Kobo safely.
