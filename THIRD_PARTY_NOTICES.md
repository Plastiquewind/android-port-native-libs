# Third-party notices

This repository builds, from pinned upstream sources, the native libraries an Android port of a Direct3D 9 PC game
bundles: DXVK with an Android WSI and the port's x86 bridge, Mesa's Turnip driver with libadrenotools, vkd3d-shader
and OpenAL Soft with Oboe. Its own code (the bridge, the WSI overlays and the build tools) comes from the Batman:
Arkham City Android port (<https://github.com/Plastiquewind/BatmanArkhamCityRecomp>), which built on phys-winner's
Unreal Tournament 3 port (<https://github.com/phys-winner/pc_decomp_ut3>), and is GPL-3.0-or-later (`LICENSE`).
The components keep their own licenses:

## Native audio runtime

The ARM64 native audio dependency is OpenAL Soft 1.25.2, using Oboe 1.11.0 for physical AAudio output, with
OpenAL Soft's EAX extension enabled. `tools/fetch_sources.py` downloads the upstream release archives (pinned by
SHA-256 in `dependencies-sources.json`) into `build/src/`, and `tools/build_native_audio.py` builds them, unmodified,
with the Android NDK and the CMake options recorded in `dependencies-audio.json`. The NDK's own
`libc++_shared.so` is shipped next to it. This repository holds no audio binaries or sources.

| Component | Revision/version | License | Notice shipped in the APK |
| --- | --- | --- | --- |
| OpenAL Soft | 1.25.2, `b2c48f7718ef3fcf67921a8b6534c4914e328970` | LGPL-2.0-or-later | `OpenAL-COPYING.txt` (its `COPYING`) |
| Oboe | 1.11.0, `b115f47593969fd67a21e9f63640ffef749b5067` | Apache-2.0 | `Oboe-LICENSE.txt` |
| LLVM libc++ shared runtime | Android NDK 27.2.12479018 | Apache-2.0 with LLVM exceptions and included notices | `LLVM-NDK-NOTICE.txt` |
| fmt bundled with OpenAL Soft | 11.2.0 | MIT | `fmt-LICENSE.txt` |
| Microsoft GSL bundled with OpenAL Soft | Snapshot in the OpenAL source tree | MIT | `GSL-LICENSE.txt` |
| PFFFT bundled with OpenAL Soft | Snapshot in the OpenAL source tree | BSD-style terms, including FFTPACK attribution | `OpenAL-PFFFT-LICENSE.txt` |

`libopenal.so` is LGPL: its complete corresponding source is the upstream release named above, and the exact build
recipe is `tools/build_native_audio.py` with `dependencies-audio.json`. The notices are staged in
`build/native-audio/licenses/` and packaged into the game's APK.

## DXVK

DXVK Native 2.4.1, revision `0cf05780abd7250c2cd713b7749cf32180157cf5`
(<https://github.com/doitsujin/dxvk>), is built by `tools/build_dxvk.py` from that revision (fetched by
`tools/fetch_sources.py`; every upstream source file is checked against `dependencies-dxvk.json`) with the overlays
in that tool. The repository keeps DXVK's zlib/libpng license `reference/dxvk/LICENSE` and the headers the port's
bridge compiles against (`reference/dxvk/include/native`, the Vulkan C headers); bundled native DirectX headers
retain their LGPL and MinGW-w64 notices, including `reference/dxvk/include/native/directx/COPYING.MinGW-w64.txt`.
The Android WSI derives from phys-winner's Frostpunk port. The x86 COM boundary and Android build
overlays are in `dxvk/`, the host's `d3d9_dxvk.c` (android-win32-d3d9-host), and `tools/build_dxvk.py`. The native D3D9 DSO is
loaded dynamically and shares the NDK libc++ runtime. A game's APK includes these license notices.

## Turnip and adrenotools

| Component | Revision/version | License | Notice |
| --- | --- | --- | --- |
| Mesa Turnip Vulkan driver (freedreno), built from source | Mesa 27.0.0-devel, `c5ef4bdfabf2e1a76d5e41ab8e5d75ddbc121275` | MIT for Mesa's core; other licenses for some files, see Mesa's `docs/license.rst` | Mesa's `docs/license.rst`, shipped in the APK |
| libadrenotools | `8fae8ce254dfc1344527e05301e43f37dea2df80` | BSD-2-Clause | `reference/adrenotools/LICENSE` |
| linkernsbypass (bundled with libadrenotools) | `aa3975893d83ef1bc84c321ec60c65fbf1287887` | BSD-2-Clause | `reference/adrenotools/lib/linkernsbypass/LICENSE` |

`tools/fetch_sources.py` checks Mesa out at the commit above into `build/src/mesa`; `tools/build_turnip.py` builds
Turnip from it, unmodified, with meson and the NDK (the options are in that tool), builds libadrenotools and its
hooks from the sources above, and packages the driver as `libport_turnip.so`. A Turnip driver the player chooses
in the launcher is the player's own file and is not distributed with the port.

## HLSL compiler (vkd3d-shader)

Shaders that no cache holds, such as the materials of mods, are compiled on the device by
vkd3d-shader 2.1 (https://gitlab.winehq.org/wine/vkd3d, release tarball
https://dl.winehq.org/vkd3d/source/vkd3d-2.1.tar.xz), LGPL-2.1-or-later, copyright the
authors listed in `reference/vkd3d/AUTHORS`; the licence is `reference/vkd3d/COPYING`.
The game's native library links it statically. `reference/vkd3d` holds the complete source it is built
from: the release's shader-compiler subset, parsers generated with GNU Bison 3.8.2 and
flex 2.6.4, a hand-written `config.h` and a stub for the unused SPIR-V backend.
`hlsl_codegen.c` and `hlsl.c` carry dated modifications marked "UT3 port" (bounded
folding loops, one walk for the expression folds, no unconditional trace). Every file is
hash-pinned in `dependencies-vkd3d.json`, and `tools/build_vkd3d.py` rebuilds the library
from it, so a changed vkd3d-shader can be built and linked in its place. The licence and
the authors list are included in the APK's third-party components page.

## PanVK for Arm Mali GPUs (optional)

`tools/fetch_panvk.py` downloads the driver pinned in `dependencies-panvk.json`: PanVK faux123 universal 2.0.0, built by
its author from Mesa 26.3.0-devel (`5a07217f`), the `mali_kbase` patches of zenithblue-oss/panvk-kbase-android and the
author's own patches. MIT license, `reference/panvk/PanVK-LICENSE.txt`. It is distributed as its author published it;
the author's own patches are not public as source.
