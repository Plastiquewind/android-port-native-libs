# android-port-native-libs: notes for agents

The native libraries an Android port bundles, built from pinned upstream sources with the NDK: DXVK native D3D9 with
an Android WSI and the port's bridge (`dxvk/`), Mesa Turnip with libadrenotools, vkd3d-shader, and OpenAL Soft with
Oboe. No prebuilt binaries are kept; see `README.md`.

## Build and test

```powershell
python tools/fetch_sources.py          # build/src and build/host-tools (pinned in dependencies-sources.json)
python tools/build_native_audio.py     # build/native-audio
python tools/build_dxvk.py             # build/dxvk (libdxvk_d3d9.so, libport_dxvk.a)
python tools/build_turnip.py           # build/turnip-runtime (libport_turnip.so)
python tools/build_vkd3d.py            # build/vkd3d
python -m unittest tests.test_dxvk_query_pools tests.test_dxvk_query_wait tests.test_dxvk_pipeline_cache_prune
python -m unittest tests.test_dxvk_elements tests.test_dxvk_scaled_spirv tests.test_dxvk_frame_rate
python -m unittest tests.test_dxvk_panvk tests.test_dxvk_release_locked
python -m unittest tests.test_dxvk_bridge8 tests.test_dxvk_d3d8_references
```

The first fetch downloads a few hundred MB and the Mesa build takes about 15 minutes: run them in the background.
Each tool writes a receipt (input and output hashes) under `build/`; the game's build checks the receipts. Tests
compile the production overlays with Visual Studio's clang on Windows and cross-compile them for Android; the
`*_gpu` fixtures run on a device over adb.

## Rules specific to this repository

- **Pins are the source of truth.** Every source archive, commit and DXVK file is pinned (`dependencies-*.json`).
  Changing a version means updating the pin and its hash in the same commit, and building from a clean `build/`.
- **Overlays, not forks.** Changes to DXVK live as overlay files in `dxvk/` (the bridge's generated parts come from
  `tools/generate_dxvk_bridge.py`); keep each overlay small and covered by a test.
- **A fresh checkout must build.** Tools must not assume folders that `fetch_sources.py` has not created yet.
- The bridge (`dxvk/bridge.cpp`; `dxvk/bridge8.cpp` for Direct3D 8, with the host's `d3d8_dxvk.inc`) is driven by the host's `d3d9_dxvk.c` (`void_dxvk_*`): change both sides together
  and run both repositories' tests, and the host's `check_host_generic.py --dir <this repository>/dxvk`.

## Rules for every change here

- **Name no game and no port.** This repository is shared by every port built on it. Code, comments, tests,
  examples and docs say "the game"; everything about a particular game lives in that game's repository. The only
  exceptions are the existing credits in `README.md` and `THIRD_PARTY_NOTICES.md`. Before committing, search the diff
  for the names of the games you know about.
- **It lives inside game repositories.** Game repositories hold this one as a git submodule at `ext/android-port-native-libs`, and its
  tools find the game repository two folders up or at `PORT_GAME_ROOT`. Test a change from a game repository that
  holds it (the android-port-template, or a real port), and keep game-repository changes out of the same commit: commit
  inside the submodule, then the game commits the new pin separately.
- **Existing ports run on this code.** Every port pins this repository and picks up a change the next time it
  moves its pin, usually without re-reading the diff. A change made for one port must not break the others:
  - Keep the current behaviour by default. New behaviour is opted into from the game repository (a `port_game.h`
    hook or macro, a `build.json` or `port.json` key), unless it is a plain bug fix that every port wants.
  - Do not rename, remove or change the meaning of anything a game repository uses: hooks, macros, configuration
    keys and their defaults, tool names and flags, file paths and formats, saved settings. When that cannot be
    avoided, keep the old form working for a while, or write in the commit message exactly what each port must
    change when it moves its pin.
  - Check the change against every game repository on this machine that holds this one (the folders next to it
    with `ext/android-port-native-libs`), not only the one you work in: build it there and run its tests with that port's
    `ext/android-port-native-libs` checked out at your commit, then put its pin back. Do not commit, stash or switch branches in a
    port you only test; leave a port with uncommitted work alone and say so. Changes to threads, locks, waits or
    GPU synchronisation also need long device runs (the devkit's `try-changes` skill).
  - Say in the commit message, and to the user, which ports were checked and which were not.
- **Match the model to the change.** Load the devkit's `orchestrate` skill first. Design changes that every port's
  behaviour rests on (threads and locks, the guest CPU model, lifter passes, rendering and GPU synchronisation, file
  and settings formats) need an Opus session; say so when the session runs on a smaller model, and let the user
  switch. A small, bounded fix with its test fits Sonnet or the devkit's `port-builder` subagent. Before a port moves
  its pin to the change, have the `change-reviewer` subagent review the diff.
- **Publishing is the maintainer's call.** Commit locally; pushing to the shared repository, tags and releases happen
  only on request.
- Write documentation in plain English prose.

The architecture and pitfalls shared by every port, and agent skills for the whole workflow, are in
[android-port-devkit](https://github.com/Plastiquewind/android-port-devkit).
