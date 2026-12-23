# Working on Kobalto

Kobalto is a fork of [Kobalt](https://github.com/nicoverbruggen/kobalt), a C++/Qt EPUB reader. It supports the **Kindle Scribe** and **Kobo**. The desktop app is only the development and test tool. Do not add other platforms; keep shared code free of device assumptions so an iOS host stays possible. When merging upstream, keep removed platforms deleted.

This file holds only cross-cutting rules. Read the one doc your task needs.

## Design rules

- Prefer the simple solution with the smallest blast radius, in the layer that owns the problem. Before a non-trivial change, compare two approaches.
- Flag bad design or duplication before extending it. If fixes start piling up or spreading to other layers, stop, rethink and tell the user. No timing tricks or host-specific workarounds that hide a symptom.
- Kobo Qt 5 (`src/hosts/kobo/nickel-qt5/`) and Qt 6 (`src/hosts/kobo/nickel-qt6/`) adapters **stay separate**, including startup. Never merge them or share adapter logic; fix and validate each on its own.
- **The page turn is sacred.** While the user can read or interact, the main thread never writes storage and never waits for another thread or process. Queue the work instead. Anything that blocks calls `mainthread::blocking()`. `mainthread::AllowBlocking` is only for moments with no input (sleep, close, power-off, USB export) ([Main-thread guard](doc/validation.md#main-thread-guard)).
- Devices have slow storage and e-ink screens. Keep IO, allocations and redraws low.

## Data safety

- Read [Storage](doc/storage.md) before touching settings, book state, bookmarks, annotations or caches. Never delete or overwrite unsupported or damaged user data. Incompatible changes need a version bump, a migration and tests. Never open the live profile database from outside.
- On engine dependency or patch changes, check [cache compatibility](doc/validation/layout.md#cache-compatibility-across-engine-updates). Clearing caches must never clear user data.
- Changes to inherited CREngine code update [UPSTREAM.md](src/engine/blaze/UPSTREAM.md).

## Map

| Path | Owns |
| --- | --- |
| `src/app/`, `src/ui/` | Reader and Library screens, shared controls |
| `src/reading/`, `src/model/`, `src/settings/` | Reading session, values, preferences |
| `src/engine/`, `src/publication/`, `src/render/` | CREngine (Blaze) adapter, EPUB, painting |
| `src/storage/`, `src/library/`, `src/dictionaries/`, `src/sync/` | Persistence, Library, StarDict, KOSync |
| `src/platform/`, `src/support/`, `src/assets/` | Headless services, diagnostics, assets |
| `src/hosts/` | `desktop/`, `kobo/`, `kindle/` (Scribe) and `shared/` |
| `cmake/`, `dependencies/`, `tools/`, `tests/` | Build, pinned third parties, checks, tests |

Docs: [building](doc/building.md), [Kindle](doc/kindle.md), [reader behaviour](doc/reader.md), [validation](doc/validation.md), [engine](doc/engines.md), [Nickel views](doc/nickel-views.md), [screen review](doc/screen-review.md), [UI copy](doc/ui-copy.md), [release evaluation](doc/release-evaluation.md).

## Build

- Use CMake presets only; no Python tooling. Fork builds have no OTA: leave the OTA fields in `.env` blank (copy `.env.example` if missing).
- Kobo builds use the pinned `kobuild` SDK images; never compile Qt for Kobo or desktop. The Scribe is the exception: it has its own SDK ([Kindle](doc/kindle.md)).
- Never edit or partly delete entries in `build/dependency-cache/` or `build/shared-build-cache/`.
- Remove build and scratch output with `cmake -DPATHS="<path1>;<path2>" -P cmake/cleanup.cmake`, never `rm -rf` on a variable path.

## Validation

Run from the repository root. Update tests when behaviour changes, and say what ran and what did not.

| Check | Command |
| --- | --- |
| Quick tests | `cmake --build --preset mac-fast-tests && ctest --preset mac-fast` |
| One area | `cmake --build --preset mac-tests && ctest --preset mac -L <area>` |
| Kindle host checks | `cmake --preset kindle-native && cmake --build --preset kindle-native && ctest --preset kindle-native` |
| Kobo Qt 5 compile | `cmake -DSDK=qt5 -P cmake/kobo/syntax.cmake` |
| Full Kobo SDK checks (before release) | `cmake --build --preset mac-kobo-checks` |
| Source rules | `cmake -P tools/checks/source-checks.cmake` |

- Before handoff: Qt 5 syntax check, quick tests and tests for the affected area (plus the Kindle checks for Kindle changes). A desktop pass does not validate a device build.
- Ask before changing an allowlist in `tools/checks/`, re-recording a baseline, opening a visible app or deploying to a device.
- Run headless Qt tools outside the agent sandbox. No fixed test waits over 100 ms.

## UI

Match the closest existing control. Read [UI copy](doc/ui-copy.md) before editing `assets/en.strings`, and list new or changed strings in your handoff.

## Git

- Work in `worktrees/<name>` on `feature/<name>`. Integrate into `dev` through a pull request on this fork (never upstream) that the owner merges, rebased to keep history linear; CI runs only then. Upstream syncs are merge commits.
- Do not stage, commit, push or publish without permission. No agent co-author. Commit messages are one imperative line.
- Format C/C++ with `.clang-format`.
- Docs live in `doc/`, edited in place. The root `README.md` belongs to the user and keeps the fork notice; the About screen keeps it too.
