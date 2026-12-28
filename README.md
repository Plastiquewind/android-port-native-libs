# android-port-native-libs

The native libraries an Android ARM64 port of a Direct3D 9 PC game bundles, built from pinned upstream sources with
the Android NDK. No prebuilt binaries are kept here; one optional driver, PanVK, is downloaded finished: `tools/fetch_sources.py` downloads the pinned sources and host
tools, and each build tool writes its libraries and a receipt (hashes of its inputs and outputs) under `build/`.

| Library | Built by | What it gives a port |
| --- | --- | --- |
| DXVK Native D3D9 (`libdxvk_d3d9.so`) and the port's bridge (`libport_dxvk.a`) | `tools/build_dxvk.py` | Direct3D 9 on Vulkan, with an Android WSI (`dxvk/wsi_android.cpp`) and the overlays in `dxvk/`: query pools, a persistent pipeline cache, scaled vertex formats in the shader, the query-wait policy, and different handling of render passes, textures and memory on PanVK (Arm Mali GPUs; `dxvk/panvk_tuning.h` lists the switches). `dxvk/bridge.cpp` adapts DXVK's COM objects to x86 guest calls. With `"direct3d8": true` in the game's `android/game/build.json`, also DXVK's Direct3D 8 (`libdxvk_d3d8.so`, a layer over the D3D9 library) with `dxvk/bridge8.cpp`, for a 32-bit guest. |
| Mesa Turnip (`libport_turnip.so`) with libadrenotools and its hooks | `tools/build_turnip.py` | A current Vulkan driver for Adreno GPUs, loaded in place of the system driver (`dxvk/turnip.inc`) |
| Mesa PanVK (`libport_panvk.so`), optional | `tools/fetch_panvk.py` | A Vulkan driver for Arm Mali GPUs, an experiment. It is a pinned download, not a build of ours: part of its author's patches is not public (`dependencies-panvk.json`). Only a port whose `port.json` names it needs or ships it. |
| vkd3d-shader (`libvkd3d_shader.a`) | `tools/build_vkd3d.py` | HLSL compiled on the device (D3DXCompileShader), from the vendored source in `reference/vkd3d` |
| OpenAL Soft with Oboe (`libopenal.so`), EAX enabled | `tools/build_native_audio.py` | Audio through AAudio, behind the host's DirectSound |

It is the native half of [android-win32-d3d9-host](https://github.com/Plastiquewind/android-win32-d3d9-host), whose
`d3d9_dxvk.c` drives the bridge (`void_dxvk_*`), and comes from the
[Batman: Arkham City Android port](https://github.com/Plastiquewind/BatmanArkhamCityRecomp). GPL-3.0-or-later for
the port's own code; every component keeps its license (`THIRD_PARTY_NOTICES.md`).

## Build

Requirements: Windows x64, Python 3.11+, the Android SDK with NDK 27.2.12479018 and its CMake (for ninja), Git for
Windows (meson's scripts call its POSIX tools), and the Vulkan SDK's `glslangValidator` for DXVK's shaders.

```powershell
python tools/fetch_sources.py          # build/src (Mesa, DXVK, OpenAL Soft, Oboe) and build/host-tools (meson, mako, win_flex_bison)
python tools/build_native_audio.py     # build/native-audio
python tools/build_dxvk.py             # build/dxvk
python tools/build_turnip.py           # build/turnip-runtime
python tools/build_vkd3d.py            # build/vkd3d
```

The first run downloads a few hundred MB and compiles Mesa (about 15 minutes); later runs reuse both. The SDK is
found through `ANDROID_SDK_ROOT`, ninja through `NINJA` or the SDK's CMake; both can also be set in `local.json`
(`android_sdk`, `ninja`) here or in the game repository that holds this one (`tools/toolchain.py`).

The pins: `dependencies-sources.json` (archives and commits), `dependencies-dxvk.json` (every DXVK source file),
`dependencies-turnip.json`, `dependencies-vkd3d.json` and `dependencies-audio.json` (build options).

Mesa is built from the pinned commit with the patches in `patches/mesa`, which `tools/build_turnip.py` applies in
name order and which are pinned by hash in `dependencies-turnip.json`. Each patch says in its own comment why it is
needed. `0001-turnip-wait-for-cp-writes-before-draws.patch` makes Turnip wait for the command processor's own memory
writes before every draw on Adreno 7xx and later GPUs; without it an Adreno 740 draws with half-written data, which
shows as flickering, stretched geometry. Adreno 6xx GPUs do not show the bug and keep Turnip's own code, since the
waits slowed a CPU-bound game there. `0002-turnip-no-ubwc-on-a7xx.patch` turns off UBWC compression for Turnip's
own images on Adreno 7xx and later: with it, an Adreno 740 hands the system frames that come out as blocks of black
whenever SurfaceFlinger composites them on the GPU (the gesture bar, the recents animation), although the display
reads them correctly. No slowdown was noticed on that GPU. `0003-turnip-continue-after-gpu-hang.patch` keeps an
application running after a GPU hang: when the kernel gives up on the hung GPU context, Turnip opens a new one and
repeats the submission instead of reporting a lost device, after which a game under DXVK waits for ever. The work in
flight is lost and the results of its queries never arrive; more than five hangs within a minute are still a lost
device.

## Using it in a game repository

Add it as a git submodule at `ext/android-port-native-libs`:

```powershell
git submodule add https://github.com/Plastiquewind/android-port-native-libs.git ext/android-port-native-libs
git submodule update --remote ext/android-port-native-libs   # later: move the pin to the latest main, then commit it
```

Fixes made from a game are committed inside `ext/android-port-native-libs` (switch it to `main` first; a submodule starts on a
detached HEAD) and pushed here before the game commits the new pin.

The game's build runs the tools above, links `build/dxvk/libport_dxvk.a` and `build/vkd3d/libvkd3d_shader.a` into
its native library, compiles the host's `d3d9_dxvk.c` with `dxvk/` and `build/dxvk/` on the include path, builds
the host's `openal.c` against `build/src/openal-soft/include`, and packages the `.so` files the receipts list.
Paths in the receipts are relative to this repository's root.

## Tests

```powershell
python -m unittest tests.test_dxvk_query_pools tests.test_dxvk_query_wait tests.test_dxvk_pipeline_cache_prune
python -m unittest tests.test_dxvk_elements tests.test_dxvk_scaled_spirv tests.test_dxvk_frame_rate
python -m unittest tests.test_dxvk_panvk
python -m unittest tests.test_dxvk_bridge8 tests.test_dxvk_d3d8_references
python -m unittest tests.test_etc2_shader_gpu      # on the phone in PORT_TEST_ANDROID
python -m unittest tests.test_dxvk_partial_clear_gpu   # the same, with the built DXVK
```

They compile the production overlays on Windows (Visual Studio's clang) and cross-compile them for Android. The
`*_gpu` fixtures run on a device over adb. So does `tests.test_dxvk_clip_variant`, which compiles a vertex shader with the built DXSO compiler
with and without clip distances; set `PORT_TEST_ANDROID` to the device's adb serial for these.
