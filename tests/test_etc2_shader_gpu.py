"""DEVICE-run dxvk/etc2_convert.comp on the GPU of PORT_TEST_ANDROID and compare every block with dxvk/etc2_convert.h.

Uses the system's Vulkan driver, or the one PORT_TEST_VULKAN names: a driver library on the device, for example a PanVK
build in /data/local/tmp (libraries next to it are found too). It also prints the time per block. No window is used."""
import os
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/etc2-shader"
NDK = Path(os.environ.get("ANDROID_NDK_HOME", Path.home() / "AppData/Local/Android/Sdk/ndk/27.2.12479018"))
ADB = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk")) / "platform-tools/adb.exe"
REMOTE = "/data/local/tmp/port-etc2-shader"


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, bc1 in (("etc2_dxt1", "true"), ("etc2_dxt5", "false")):
        subprocess.run([str(NDK / "shader-tools/windows-x86_64/glslc.exe"), "-fshader-stage=compute", "--target-env=vulkan1.1",
                        "-O", f"-DBC1={bc1}", str(ROOT / "dxvk/etc2_convert.comp"), "-o", str(OUT / f"{name}.spv")], check=True)
        data = (OUT / f"{name}.spv").read_bytes()
        words = ",".join(f"0x{int.from_bytes(data[i:i + 4], 'little'):08x}u" for i in range(0, len(data), 4))
        (OUT / f"{name}.inc").write_text(f"static const uint32_t {name}[] = {{{words}}};\n", encoding="utf-8")
    binary = OUT / "test_etc2_shader_gpu"
    subprocess.run([str(NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe"), "--target=aarch64-linux-android29",
                    "-std=c++17", "-O2", "-Wall", "-static-libstdc++", "-Wl,-z,max-page-size=16384",
                    str(ROOT / "tests/test_etc2_shader_gpu.cpp"), "-I", str(OUT), "-ldl", "-o", str(binary)], check=True)
    return binary


@unittest.skipUnless(os.environ.get("PORT_TEST_ANDROID"), "set PORT_TEST_ANDROID to a phone's adb serial")
class Etc2ShaderGpuTest(unittest.TestCase):
    def test_same_blocks_as_the_cpu(self):
        binary = build()
        adb = [str(ADB), "-s", os.environ["PORT_TEST_ANDROID"]]
        driver = os.environ.get("PORT_TEST_VULKAN", "")
        subprocess.run([*adb, "shell", "mkdir", "-p", REMOTE], check=True)
        try:
            subprocess.run([*adb, "push", str(binary), REMOTE + "/"], check=True, capture_output=True)
            subprocess.run([*adb, "shell", "chmod", "755", REMOTE + "/test_etc2_shader_gpu"], check=True)
            folder = f"LD_LIBRARY_PATH={driver.rpartition('/')[0]} " if driver else ""
            result = subprocess.run([*adb, "shell", f"{folder}{REMOTE}/test_etc2_shader_gpu '{driver}'"],
                                    capture_output=True, text=True, timeout=120)
        finally:
            subprocess.run([*adb, "shell", "rm", "-rf", REMOTE], check=False)
        print(result.stdout)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("\nok", result.stdout)


if __name__ == "__main__":
    unittest.main()
