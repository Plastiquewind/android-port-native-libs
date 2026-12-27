"""DEVICE-run tests/test_dxvk_partial_clear_gpu.cpp with the built DXVK on PORT_TEST_ANDROID: random clears of parts of
targets mixed with draws, copies, fills and reads, every pixel compared with a model on the CPU.

PORT_TEST_VULKAN names the driver library on the device, for example a PanVK build in /data/local/tmp; without it DXVK
uses the system's Vulkan. PORT_TEST_SEEDS is the number of runs (default 6). Every seed runs as DXVK is, and without the
"colors" switch of dxvk/panvk_tuning.h, which only PanVK has. No window is used."""
import os
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/partial-clear"
DXVK = ROOT / "build/dxvk"
NDK = Path(os.environ.get("ANDROID_NDK_HOME", Path.home() / "AppData/Local/Android/Sdk/ndk/27.2.12479018"))
ADB = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk")) / "platform-tools/adb.exe"
REMOTE = "/data/local/tmp/port-partial-clear"
NAME = "test_dxvk_partial_clear_gpu"


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    include = ROOT / "build/src/dxvk/include/native"
    subprocess.run([str(NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe"), "--target=aarch64-linux-android29",
                    "-std=c++17", "-O2", "-Wall", "-static-libstdc++", "-Wl,-z,max-page-size=16384",
                    "-I", str(include / "directx"), "-I", str(include / "windows"),
                    str(ROOT / f"tests/{NAME}.cpp"), "-ldl", "-o", str(OUT / NAME)], check=True)
    return OUT / NAME


@unittest.skipUnless(os.environ.get("PORT_TEST_ANDROID"), "set PORT_TEST_ANDROID to a phone's adb serial")
class PartialClearGpuTest(unittest.TestCase):
    def test_every_pixel(self):
        binary = build()
        adb = [str(ADB), "-s", os.environ["PORT_TEST_ANDROID"]]
        driver = os.environ.get("PORT_TEST_VULKAN", "")
        folders = ":".join(filter(None, (REMOTE, driver.rpartition("/")[0])))
        subprocess.run([*adb, "shell", "mkdir", "-p", REMOTE], check=True)
        try:
            for file in (binary, DXVK / "libdxvk_d3d9.so", DXVK / "libc++_shared.so"):
                subprocess.run([*adb, "push", str(file), REMOTE + "/"], check=True, capture_output=True)
            subprocess.run([*adb, "shell", "chmod", "755", f"{REMOTE}/{NAME}"], check=True)
            for seed in range(1, int(os.environ.get("PORT_TEST_SEEDS", "6")) + 1):
                for tuning in ("", "VOID_PANVK_TUNING=-colors "):
                    result = subprocess.run([*adb, "shell", f"cd {REMOTE} && LD_LIBRARY_PATH={folders} DXVK_LOG_LEVEL=warn "
                                             f"{tuning}./{NAME} '{driver}' {seed} 6000"], capture_output=True, text=True, timeout=120)
                    print(tuning or "as it is", result.stdout.strip().splitlines()[-1:])
                    self.assertEqual(result.returncode, 0, result.stdout[-3000:] + result.stderr[-3000:])
        finally:
            subprocess.run([*adb, "shell", "rm", "-rf", REMOTE], check=False)


if __name__ == "__main__":
    unittest.main()
