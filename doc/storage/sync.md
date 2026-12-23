# Sync storage

## KOSync account

`kosync.json` holds the optional KOSync account, apart from book data and caches. Standard KOSync uses schema 1. Basic accounts use schema 2.

- It holds the server URL (HTTP or HTTPS), the username, a reusable authentication key, a persistent device ID and the sync mode.
- For standard KOSync, the key is the MD5 derived from the password. For Calibre-Web Basic authentication, the key is the Base64-encoded username and password after a `Basic ` prefix. Base64 is reversible. Where supported, use a revocable app password. Basic credentials require an HTTPS URL.
- Successful Basic sign-in upgrades the account to schema 2 and keeps its device ID and settings. Signing out removes the credential and writes schema 1 again. An older Kobalt build moves a schema 2 account into profile backups.
- A missing file means signed out. An empty server URL is valid only when signed out. Signing out clears the key.
- Writes are atomic and ask for owner-only permissions where the file system allows it. Kobo's FAT profile stays readable over USB. This is a profile file, not a system credential store.
- Invalid or unsupported files block writes and stay as they are. Profile preparation moves invalid JSON and unsupported schemas into `backups/`.
- Copying the file also copies the device ID. Sign in on each device instead.

Optional fields survive account edits in both schemas.

| Field | Values | Default | Notes |
| --- | --- | --- | --- |
| `server_system` | Text | none | The product identified when signing in or opening Sync settings with a saved account. Unknown values use the generic KOSync label. |
| `last_sync` | UTC ISO 8601 | none | See [Last sync time](#last-sync-time). |
| `device_name` | text, at most 128 UTF-16 code units, no control characters | platform name | Renaming keeps the device ID and `last_sync`. |
| `match_method` | `binary`, `filename` | `binary` | An unsupported value blocks writes. A change clears `last_sync` and keeps the account and device ID. |
| `send_metadata` | Boolean | `false` | Adds the file name, title and authors to progress uploads. |
| `manual_smart_sync` | Boolean | `false` | With `automatic` off, a manual sync keeps the furthest position and asks if the order is unknown. Missing or invalid values select Fully manual. |
| `manual_explanation` | Boolean | `true` | Set to false after the user confirms the toolbar explanation. |
| `sync_interval_minutes` | `0`, `1`, `5`, `15`, `30`, `60`, `-1` | `15` | How often an open book syncs a changed position. `0` is every page. `-1` is never. |
| `wake_wifi` | Boolean | `false` | Lets periodic syncs turn on Wi-Fi. |
| `sync_on_open`, `sync_on_sleep_wake`, `sync_on_close` | Boolean | `true` | Turn each sync moment on or off. |
| `auto_apply_forward` | Boolean | `false` | Applies a later reading position during automatic sync. |

- Invalid values for every field except `match_method` use the default and do not block writes.
- Accounts saved before `sync_interval_minutes` existed sync every 15 minutes while reading. Before, they synced on every page.

### Last sync time

- `last_sync` is the last successful progress exchange for this account on this device. Failed and cancelled exchanges do not change it.
- Changing the server, username or `match_method` clears it.
- A successful exchange updates it in memory. Sleep, closing the book (also for USB and power-off) and account or settings edits save it.
- Sleep writes nothing if no exchange succeeded since the last write. A sync that ends while the device sleeps queues its own write and does not wait.
- A crash can lose the time. It is informational only.
- A delayed write keeps newer account settings and never brings back a removed or changed account.
