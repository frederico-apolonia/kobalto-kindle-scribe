# Install Kobalt on Kobo

Install only this fork's package, never one from the original Kobalt's website or releases. [Installation instructions](../installation.md) say where to get it, what to back up first and why.

Choose the package for your Kobo’s firmware version.

| Firmware | Package |
| --- | --- |
| 4.38.21908 or later 4.x | Qt 5 (`qt5`) |
| 5.18 or later 5.x, or 6.x | Qt 6 (`qt6`) |

1. Connect your Kobo to your computer.
2. Extract the package into the root of the Kobo drive, over the existing folders. Do not replace the `.adds` folder itself.
3. Eject the Kobo and disconnect USB. The device installs Kobalt and restarts.

## Update

Back up, then copy the newer package as above. Builds of this fork have no update service, so Kobalt offers no updates.

## Uninstall

Delete `.adds/kobalt/releases/uninstall` from the Kobo drive. Older builds use `.adds/kobalt/uninstall`. Eject the Kobo and restart it if it does not restart automatically. Nickel resumes opening books. Your Kobalt settings and reading data stay on the drive.

If Kobalt had stopped loading, delete `.adds/kobalt/.initialized` before you [reinstall it](../installation.md#reinstall-after-kobalt-stopped-loading).
