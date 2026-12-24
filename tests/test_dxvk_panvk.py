"""HOST-run checks of what DXVK does differently on PanVK (tools/panvk_overlay.py): that other drivers keep upstream's
behaviour, the DXT to ETC2 conversion against a separate decoder, the shadow volume boxes, the choice of the CPU core
and the reading of the GPU's own formats. No device and no DXVK sources needed."""
from pathlib import Path
import re
import subprocess
import unittest

from tests.host_environment import environment

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/dxvk-panvk"


class PanvkTest(unittest.TestCase):
    def test_parts_without_a_gpu(self):
        OUT.mkdir(parents=True, exist_ok=True)
        env, link = environment("x64")
        exe = OUT / "panvk.exe"
        # The installed VS2026 STL needs a newer Clang than the NDK's clang-cl: MSVC's own cl for C++.
        subprocess.run([str(link.parent / "cl.exe"), "/nologo", "/std:c++17", "/O2", "/EHsc", "/W3",
                        "/D_CRT_SECURE_NO_WARNINGS", str(ROOT / "tests/test_dxvk_panvk.cpp"),
                        f"/Fo{OUT / 'panvk.obj'}", f"/Fe{exe}"], env=env, check=True)
        result = subprocess.run([str(exe)], text=True, capture_output=True, timeout=120)
        print(result.stdout)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_every_hook_in_the_device_checks_the_driver(self):
        """Each entry point DXVK calls returns, or does upstream's work, unless its switch is on."""
        text = (ROOT / "dxvk/panvk_device.inc").read_text(encoding="utf-8")
        for name, switch in (("PassKeepsColor", "marking"), ("PanvkFrame", "active"), ("ShadowVolume", "shadowBoxes"),
                             ("ShadowPassDraw", "shadowBoxes"), ("ShadowPassClear", "shadowBoxes")):
            body = re.search(rf"D3D9DeviceEx::{name}\(.*?\{{(.*?)return", text, re.S)
            self.assertIn(f"!m_panvk.{switch}", body.group(1), name)


if __name__ == "__main__":
    unittest.main()
