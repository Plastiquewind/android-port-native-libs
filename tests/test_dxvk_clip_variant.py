"""DEVICE-run DXVK's D3D9 vertex shader compiler with and without clip distances (tests/test_dxvk_clip_variant.cpp).

Every D3D9 vertex shader is compiled twice (tools/build_dxvk.py): the normal SPIR-V writes six clip distances,
the variant bound while D3DRS_CLIPPLANEENABLE is 0 writes none. The fixture links the built DXSO compiler
(build/dxvk static libraries and the D3D9 fixed-function helpers it calls) and compiles one vs_3_0 shader both
ways; both must keep their Position output and only the normal one may declare ClipDistance. Nothing is drawn,
so the device's GPU driver plays no part.

Needs build/dxvk (python tools/build_dxvk.py); skipped without it or without PORT_TEST_ANDROID."""
import os
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/dxvk-clip-variant"
BUILD = ROOT / "build/dxvk"
SOURCE = ROOT / "build/dxvk-source"
NDK = Path(os.environ.get("ANDROID_NDK_HOME", Path.home() / "AppData/Local/Android/Sdk/ndk/27.2.12479018"))
ADB = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk")) / "platform-tools/adb.exe"
REMOTE = "/data/local/tmp/port-clip-variant"
LIBRARIES = ("src/dxso/libdxso.a", "src/dxvk/libdxvk.a", "src/wsi/libwsi.a", "src/vulkan/libvkcommon.a",
             "src/spirv/libspirv.a", "src/util/libutil.a", "subprojects/libdisplay-info/libdisplay-info.a")


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    fixed_function = next(BUILD.glob("src/d3d9/*.p/d3d9_fixed_function.cpp.o"))
    binary = OUT / "test_dxvk_clip_variant"
    includes = []
    for folder in ("src", "include", "include/native/windows", "include/native/directx", "include/vulkan/include",
                   "include/spirv/include"):
        includes += ["-I", SOURCE / folder]
    command = [NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe", "--target=aarch64-linux-android29",
               "-std=c++17", "-O1", "-DDXVK_WSI_ANDROID", *includes, ROOT / "tests/test_dxvk_clip_variant.cpp",
               fixed_function, *(BUILD / library for library in LIBRARIES), "-static-libstdc++", "-landroid", "-ldl",
               "-llog", "-Wl,-z,max-page-size=16384", "-o", binary]
    subprocess.run([str(part) for part in command], check=True)
    return binary


@unittest.skipUnless((BUILD / "src/dxso/libdxso.a").exists(), "needs build/dxvk (python tools/build_dxvk.py)")
@unittest.skipUnless(os.environ.get("PORT_TEST_ANDROID"), "set PORT_TEST_ANDROID to a phone's adb serial")
class ClipVariantTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        binary = build()
        cls.adb = [str(ADB), "-s", os.environ["PORT_TEST_ANDROID"]]
        subprocess.run([*cls.adb, "shell", "mkdir", "-p", REMOTE], check=True)
        subprocess.run([*cls.adb, "push", str(binary), REMOTE + "/"], check=True, capture_output=True)
        subprocess.run([*cls.adb, "shell", "chmod", "755", REMOTE + "/test_dxvk_clip_variant"], check=True)

    @classmethod
    def tearDownClass(cls):
        subprocess.run([*cls.adb, "shell", "rm", "-rf", REMOTE], check=False)

    def test_variant_has_no_clip_distances(self):
        result = subprocess.run([*self.adb, "shell", f"cd {REMOTE} && ./test_dxvk_clip_variant"],
                                capture_output=True, text=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn("Shader without Position output", result.stdout + result.stderr)
        found = {m[1]: (int(m[2]), int(m[3]), int(m[4]))
                 for m in re.finditer(r"^(\w+): position (\d+) clip (\d+) words (\d+)", result.stdout, re.M)}
        self.assertEqual(set(found), {"normal", "noclip"}, result.stdout)
        self.assertEqual(found["normal"][:2], (1, 1))
        self.assertEqual(found["noclip"][:2], (1, 0))
        self.assertLess(found["noclip"][2], found["normal"][2])
