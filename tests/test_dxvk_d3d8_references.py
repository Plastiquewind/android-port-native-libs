"""What DXVK's Direct3D 8 device creates is gone once the game deletes it or releases the device (test_dxvk_d3d8_references.cpp,
run on Windows). The source is the one build_dxvk.py composed, so build DXVK first."""
import importlib.util
from pathlib import Path
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/dxvk-d3d8-references'
BUILT = ROOT / 'build/dxvk-source/src'       # with this repository's changes
UPSTREAM = ROOT / 'build/src/dxvk/src'


def method(text, name):
    start = text.index('  HRESULT STDMETHODCALLTYPE D3D8Device::' + name + '(')
    return text[start:text.index('\n  }\n', start) + 5]


def run(tree, folder):
    """Compiles the fixture with the methods of the DXVK sources in `tree` and gives the finished process."""
    source = (tree / 'd3d8/d3d8_device.cpp').read_text(encoding='utf-8')
    folder.mkdir(parents=True, exist_ok=True)
    com = (tree / 'util/com/com_pointer.h').read_text(encoding='utf-8')
    (folder / 'com.inc').write_text(com[com.index('namespace dxvk {'):], encoding='utf-8')
    (folder / 'actual.inc').write_text('\n'.join(method(source, name) for name in
        ('CreatePixelShader', 'DeletePixelShader', 'CreateStateBlock', 'DeleteStateBlock')), encoding='utf-8')
    spec = importlib.util.spec_from_file_location('references_host', ROOT / 'tests/host_environment.py')
    host = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(host)
    env, linker = host.environment('x64')
    for command in [[str(linker.parent / 'cl.exe'), '/nologo', '/O2', '/std:c++17', '/EHs', '/W3', '/I' + str(folder), '/c',
                     str(ROOT / 'tests/test_dxvk_d3d8_references.cpp'), '/Fo' + str(folder / 'test.obj')],
                    [str(linker), '/nologo', str(folder / 'test.obj'), '/OUT:' + str(folder / 'test.exe')]]:
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, timeout=120)
        if result.returncode:
            raise AssertionError((result.stdout + result.stderr).decode(errors='replace'))
    return subprocess.run([str(folder / 'test.exe')], capture_output=True, timeout=60)


class ReferencesTest(unittest.TestCase):
    def test_nothing_stays(self):
        result = run(BUILT, OUT / 'built')
        self.assertEqual(result.returncode, 0, result.stdout.decode(errors='replace'))

    def test_the_fixture_sees_the_leaks_of_upstream(self):
        output = run(UPSTREAM, OUT / 'upstream').stdout
        self.assertIn(b'pixel shader deleted: 1 objects alive', output)
        self.assertIn(b'state block deleted: ', output)


if __name__ == '__main__':
    unittest.main()
