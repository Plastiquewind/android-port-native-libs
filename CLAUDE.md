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
python -m unittest tests.test_dxvk_elements tests.test_dxvk_scaled_spirv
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
- The bridge (`dxvk/bridge.cpp`) is driven by the host's `d3d9_dxvk.c` (`void_dxvk_*`): change both sides together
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
- **Publishing is the maintainer's call.** Commit locally; pushing to the shared repository, tags and releases happen
  only on request.
- Write documentation in plain English prose.

The architecture and pitfalls shared by every port, and agent skills for the whole workflow, are in
[android-port-devkit](https://github.com/Plastiquewind/android-port-devkit).
