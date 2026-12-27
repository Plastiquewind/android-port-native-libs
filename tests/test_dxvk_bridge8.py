"""The Direct3D 8 bridge's shader scan and lock flags (test_dxvk_bridge8.cpp, run on Windows on the production code),
and the bridge compiles strictly for Android."""
import importlib.util
import os
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/dxvk-bridge8'


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def section(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]


class Bridge8Test(unittest.TestCase):
    def test_shader_scan_and_lock_flags(self):
        source = (ROOT / 'dxvk/bridge8.cpp').read_text(encoding='utf-8')
        OUT.mkdir(parents=True, exist_ok=True)
        (OUT / 'actual.inc').write_text(section(source, 'const DWORD *shader_code(', 'const DWORD *vertex_declaration(') +
                                        section(source, 'uint32_t effective_flags(', '\n') + '\n')
        env, linker = load('bridge8_host', ROOT / 'tests/host_environment.py').environment('x64')
        for command in [[str(linker.parent / 'cl.exe'), '/nologo', '/O2', '/std:c++17', '/EHs', '/W3', '/I' + str(OUT), '/c',
                         str(ROOT / 'tests/test_dxvk_bridge8.cpp'), '/Fo' + str(OUT / 'test.obj')],
                        [str(linker), '/nologo', str(OUT / 'test.obj'), '/OUT:' + str(OUT / 'test.exe')], [str(OUT / 'test.exe')]]:
            result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, timeout=120)
            self.assertEqual(result.returncode, 0, (result.stdout + result.stderr).decode(errors='replace'))

    def test_compiles_strictly_for_android(self):
        load('generate_dxvk_bridge', ROOT / 'tools/generate_dxvk_bridge.py').direct3d8()
        OUT.mkdir(parents=True, exist_ok=True)
        llvm = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk')) / 'ndk/27.2.12479018/toolchains/llvm/prebuilt/windows-x86_64/bin'
        command = [str(llvm / 'clang++.exe'), '--target=aarch64-linux-android29', '-std=c++17', '-O2', '-fPIC', '-Wall', '-Wextra', '-Werror',
                   '-Wno-extern-c-compat', '-Wno-missing-field-initializers']
        for path in ['reference/dxvk/include/native/windows', 'reference/dxvk/include/native/directx', 'reference/dxvk/include/vulkan/include', 'build/dxvk']:
            command += ['-I', str(ROOT / path)]
        result = subprocess.run(command + ['-c', str(ROOT / 'dxvk/bridge8.cpp'), '-o', str(OUT / 'strict.o')], cwd=ROOT, capture_output=True, timeout=120)
        self.assertEqual(result.returncode, 0, (result.stdout + result.stderr).decode(errors='replace'))


if __name__ == '__main__':
    unittest.main()
