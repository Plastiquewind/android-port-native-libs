"""Build the custom GPU driver runtime: Mesa's Turnip (freedreno Vulkan) from source, and libadrenotools with its
hook libraries, which load it in place of the system driver. Sources come from tools/fetch_sources.py
(build/src/mesa at the pinned commit); this tool never downloads.

Turnip is configured with meson for Android (KGSL kernel interface, the Android stub libraries) and built with the
NDK. On a Windows host two quirks are handled: git's symlinks are resolved by fetch_sources.py, and win_flex's
lexers include <io.h>, which build/turnip-mesa/compat/io.h maps to <unistd.h>.

The patches in patches/mesa (pinned in dependencies-turnip.json like the helper sources) are applied to the Mesa
tree before the build, in name order; a patch already in the tree is left as it is."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

import toolchain as local_paths

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/turnip-runtime"
MESA = ROOT / "build/src/mesa"
MESA_BUILD = ROOT / "build/turnip-mesa"
HOST_TOOLS = ROOT / "build/host-tools"
MESA_OPTIONS = ["-Dbuildtype=release", "-Dplatforms=android", "-Dplatform-sdk-version=30", "-Dandroid-stub=true",
                "-Dgallium-drivers=", "-Dvulkan-drivers=freedreno", "-Dfreedreno-kmds=kgsl", "-Degl=disabled",
                "-Dglx=disabled", "-Dgles1=disabled", "-Dgles2=disabled", "-Dopengl=false", "-Dllvm=disabled",
                "-Dzstd=disabled", "-Dvulkan-beta=true"]
LIBRARIES = ("libadrenotools.so", "libhook_impl.so", "libmain_hook.so",
             "libfile_redirect_hook.so", "libgsl_alloc_hook.so", "libport_turnip.so")


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def mesa_patches():
    """The pinned Mesa patches, in the order they are applied."""
    return sorted((ROOT / "patches/mesa").glob("*.patch"))


def apply_mesa_patches():
    """Apply each patch in patches/mesa unless the tree already holds it."""
    for patch in mesa_patches():
        applied = subprocess.run(["git", "-C", str(MESA), "apply", "--reverse", "--check", str(patch)],
                                 capture_output=True)
        if applied.returncode == 0:
            continue
        result = subprocess.run(["git", "-C", str(MESA), "apply", str(patch)], capture_output=True, text=True)
        if result.returncode != 0:
            raise SystemExit(f"Mesa patch {patch.name} does not apply to build/src/mesa ({result.stderr.strip()}); "
                             "restore the tree to the pinned commit and run this tool again")
        print("applied", patch.name, flush=True)


def build_mesa(ndk, ninja):
    """libvulkan_freedreno.so from build/src/mesa, stripped; returns its path."""
    if not (MESA / "meson.build").is_file():
        raise SystemExit("Mesa sources missing: run python tools/fetch_sources.py")
    apply_mesa_patches()
    bin_dir = (ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin").as_posix() + "/"
    compat = MESA_BUILD / "compat"
    compat.mkdir(parents=True, exist_ok=True)
    (compat / "io.h").write_text("/* win_flex lexers include <io.h> and call _isatty/_fileno. */\n"
                                 "#include <unistd.h>\n#include <stdio.h>\n#define _isatty isatty\n#define _fileno fileno\n")
    args = [f"-ffile-prefix-map={MESA.as_posix()}=mesa", f"-ffile-prefix-map={MESA_BUILD.as_posix()}=build",
            f"-I{compat.as_posix()}"]
    cross = MESA_BUILD / "cross.ini"
    cross.write_text("\n".join([
        "[binaries]",
        f"c = ['{bin_dir}clang.exe', '--target=aarch64-linux-android30']",
        f"cpp = ['{bin_dir}clang++.exe', '--target=aarch64-linux-android30']",
        f"ar = '{bin_dir}llvm-ar.exe'", f"strip = '{bin_dir}llvm-strip.exe'", f"nm = '{bin_dir}llvm-nm.exe'",
        f"objcopy = '{bin_dir}llvm-objcopy.exe'", "c_ld = 'lld'", "cpp_ld = 'lld'", "",
        "[built-in options]", f"c_args = {args!r}", f"cpp_args = {args!r}", "c_link_args = ['-Wl,-z,max-page-size=16384']",
        "cpp_link_args = ['-static-libstdc++', '-Wl,-z,max-page-size=16384']", "",
        "[host_machine]", "system = 'android'", "cpu_family = 'aarch64'", "cpu = 'armv8'", "endian = 'little'", ""]))
    env = dict(os.environ, PYTHONPATH=str(HOST_TOOLS / "python"))
    # Mesa's freedreno XML-include check globs with Windows separators and compares them in awk; it skips itself
    # without awk, so Git for Windows' awk is kept off this build's PATH.
    path = [d for d in env["PATH"].split(os.pathsep) if d and not (Path(d) / "awk.exe").is_file()]
    env["PATH"] = os.pathsep.join([str(HOST_TOOLS / "winflexbison"), str(Path(ninja).parent), *path])
    build = MESA_BUILD / "build"
    stamp = MESA_BUILD / "configured.json"
    wanted = json.dumps({"cross": cross.read_text(), "options": MESA_OPTIONS}, sort_keys=True)
    if not (build / "build.ninja").is_file() or not stamp.is_file() or stamp.read_text() != wanted:
        if build.exists():
            shutil.rmtree(build)
        subprocess.run([sys.executable, "-m", "mesonbuild.mesonmain", "setup", str(build), str(MESA),
                        "--cross-file", str(cross), *MESA_OPTIONS], env=env, check=True)
        stamp.write_text(wanted)
    subprocess.run([str(ninja), "-C", str(build), "src/freedreno/vulkan/libvulkan_freedreno.so"], env=env, check=True)
    driver = MESA_BUILD / "libvulkan_freedreno.so"
    subprocess.run([bin_dir + "llvm-strip.exe", "--strip-unneeded", "-o", str(driver),
                    str(build / "src/freedreno/vulkan/libvulkan_freedreno.so")], check=True)
    return driver


def main():
    pins = json.loads((ROOT / "dependencies-turnip.json").read_text())
    for name, expected in pins["source_files"].items():
        if sha(ROOT / name) != expected:
            raise ValueError("Turnip helper source hash mismatch: " + name)
    pinned = pins.get("mesa_patches", {})
    present = {patch.relative_to(ROOT).as_posix() for patch in mesa_patches()}
    if set(pinned) != present:
        raise ValueError("Mesa patches differ from the pins: " + ", ".join(sorted(set(pinned) ^ present)))
    for name, expected in pinned.items():
        if sha(ROOT / name) != expected:
            raise ValueError("Mesa patch hash mismatch: " + name)
    sdk = local_paths.android_sdk()
    ndk = sdk / "ndk/27.2.12479018"
    ninja = local_paths.ninja()
    cmake = next(iter(sorted((sdk / "cmake").glob("*/bin/cmake.exe"))), None) or Path(shutil.which("cmake") or "cmake")
    driver = build_mesa(ndk, ninja)
    native, runtime = OUT / "native", OUT / "runtime"
    # No build machine paths in the libraries' __FILE__ strings.
    prefix_maps = f"-ffile-prefix-map={ROOT.as_posix()}=. -ffile-prefix-map={sdk.as_posix()}=sdk"
    subprocess.run([str(x) for x in [cmake, "-S", ROOT / "reference/adrenotools", "-B", native,
        "-DCMAKE_C_FLAGS=" + prefix_maps, "-DCMAKE_CXX_FLAGS=" + prefix_maps,
        "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + str(ninja),
        "-DCMAKE_TOOLCHAIN_FILE=" + str(ndk / "build/cmake/android.toolchain.cmake"),
        "-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=android-30", "-DANDROID_STL=c++_shared",
        "-DBUILD_SHARED_LIBS=ON", "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384"]], check=True)
    subprocess.run([str(cmake), "--build", str(native), "--parallel", "4"], check=True)
    runtime.mkdir(parents=True, exist_ok=True)
    sources = {"libadrenotools.so": native / "libadrenotools.so", "libport_turnip.so": driver}
    sources.update({name: native / "src/hook" / name for name in LIBRARIES[1:-1]})
    for name, source in sources.items():
        data = source.read_bytes()
        if data[:5] != b"\x7fELF\x02" or struct.unpack_from("<HH", data, 16) != (3, 183):
            raise ValueError("Custom GPU library is not an AArch64 ELF DSO: " + name)
        for index in range(struct.unpack_from("<H", data, 56)[0]):
            offset = struct.unpack_from("<Q", data, 32)[0] + index * struct.unpack_from("<H", data, 54)[0]
            if struct.unpack_from("<I", data, offset)[0] == 1 and struct.unpack_from("<Q", data, offset + 48)[0] < 16384:
                raise ValueError("Custom GPU PT_LOAD alignment is below 16KiB: " + name)
        shutil.copyfile(source, runtime / name)
    licenses = runtime / "licenses"
    licenses.mkdir(exist_ok=True)
    for name, source in {
        "adrenotools.BSD-2-Clause.txt": ROOT / "reference/adrenotools/LICENSE",
        "linkernsbypass.BSD-2-Clause.txt": ROOT / "reference/adrenotools/lib/linkernsbypass/LICENSE",
        "Mesa-license.rst": MESA / "docs/license.rst",
    }.items():
        shutil.copyfile(source, licenses / name)
    mesa_commit = json.loads((ROOT / "dependencies-sources.json").read_text())["git"]["mesa"]["commit"]
    receipt = {"mesa_commit": mesa_commit, "mesa_options": MESA_OPTIONS, "mesa_patches": pinned,
        "adrenotools_revision": pins["adrenotools_revision"],
        "linkernsbypass_revision": pins["linkernsbypass_revision"], "build_tool_sha256": sha(Path(__file__)),
        "input_pins_sha256": sha(ROOT / "dependencies-turnip.json"), "driver_sha256": sha(driver),
        "outputs": [{"path": (runtime / name).relative_to(ROOT).as_posix(), "bytes": (runtime / name).stat().st_size,
                     "sha256": sha(runtime / name)} for name in LIBRARIES],
        "licenses": [{"path": p.relative_to(ROOT).as_posix(), "sha256": sha(p)} for p in sorted(licenses.iterdir())],
        "gameplay_verified": False, "system_driver_changed": False}
    (OUT / "build-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2))


if __name__ == "__main__":
    main()
