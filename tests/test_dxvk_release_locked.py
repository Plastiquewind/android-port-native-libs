"""An object released while locked leaves no lock entry in the 32-bit bridge (test_dxvk_release_locked.cpp, run on Windows)."""
import importlib.util
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/dxvk-release-locked'


def section(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]


class ReleaseLockedTest(unittest.TestCase):
    def check_bridge(self, name, prefix):
        source = (ROOT / 'dxvk' / name).read_text(encoding='utf-8')
        release = section(source, f'uint32_t void_{prefix}_native_release(void *p){{', '}return refs;')
        self.assertIn('if(!refs){', release)
        self.assertIn('drop_mappings(p);', release)
        word = 'uint32_t'
        actual = [section(source, 'struct Mapping', '\n'), '\n',
                  f'static {word} guest_address(void *p){{return {word}(reinterpret_cast<uintptr_t>(p));}}\n',
                  f'static void void_{prefix}_guest_free({word}){{--live;}}\n',
                  f'static void void_{prefix}_host_log(const char*){{++logged;}}\n',
                  section(source, 'void free_mapping(', '\n'), '\n',
                  section(source, 'std::map<std::pair<void*,uint32_t>,Mapping> mappings;', '\n'), '\n']
        actual += [section(source, 'void retain_mapping(', 'void flush_mapping(')]
        out = OUT / prefix
        out.mkdir(parents=True, exist_ok=True)
        (out / 'release_locked_actual.inc').write_text(''.join(actual), encoding='utf-8')
        spec = importlib.util.spec_from_file_location('release_host', ROOT / 'tests/host_environment.py')
        host = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(host)
        env, linker = host.environment('x64')
        for command in ([str(linker.parent / 'cl.exe'), '/nologo', '/O2', '/std:c++17', '/EHsc', '/W3', '/I' + str(out), '/c',
                         str(ROOT / 'tests/test_dxvk_release_locked.cpp'), '/Fo' + str(out / 'test.obj')],
                        [str(linker), '/nologo', str(out / 'test.obj'), '/OUT:' + str(out / 'test.exe')],
                        [str(out / 'test.exe')]):
            result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, timeout=120)
            output = (result.stdout + result.stderr).decode(errors='replace')
            self.assertEqual(result.returncode, 0, output)
        self.assertIn('ok', output)

    def test_bridge(self):
        self.check_bridge('bridge.cpp', 'dxvk')


if __name__ == '__main__':
    unittest.main()
