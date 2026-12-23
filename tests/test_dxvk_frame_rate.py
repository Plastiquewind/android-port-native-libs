"""HOST-run DXVK's frame limiter with the overlay that changes its rate while a game runs.

The overlay's own replace() steps for the limiter are taken from tools/build_dxvk.py and applied to the pinned
source; that file and upstream's are compiled with MSVC against small stand-ins for the clock, the sleep and the
environment. Time is simulated, so frame intervals are exact. No device. Needs the DXVK sources (tools/fetch_sources.py)."""
import ast
from pathlib import Path
import subprocess
import sys
import unittest

from tests.host_environment import environment

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/dxvk-frame-rate"
sys.path.insert(0, str(ROOT / "tools"))
import build_dxvk  # noqa: E402

LIMITER, SYMBOLS = "src/util/util_fps_limiter.cpp", "src/d3d9/d3d9.sym"

HEADERS = {
    "thread.h": r'''#pragma once
#include <chrono>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#define __attribute__(x)                               // MSVC has none
namespace dxvk {
  using mutex = std::mutex;
  struct high_resolution_clock {                       // simulated: only sleeps and the harness's work move it
    using duration = std::chrono::nanoseconds; using rep = duration::rep; using period = duration::period;
    using time_point = std::chrono::time_point<high_resolution_clock>;
    static inline time_point time = time_point(std::chrono::seconds(1000));
    static time_point now() { return time; }
  };
}''',
    "util_time.h": "#pragma once\n",
    "util_env.h": '#pragma once\nnamespace dxvk::env { inline std::string rate; '
                  'inline std::string getEnvVar(const char* n) { return std::string(n) == "DXVK_FRAME_RATE" ? rate : ""; } }\n',
    "util_sleep.h": '#pragma once\nnamespace dxvk { struct Sleep { using T = high_resolution_clock::time_point; '
                    'static T sleepUntil(T, T to) { return high_resolution_clock::time = to; } }; }\n',
    "util_string.h": '#pragma once\nnamespace dxvk::str { template<typename... A> std::string format(const A&...) { return ""; } }\n',
    "log/log.h": '#pragma once\nnamespace dxvk { struct Logger { static void info(const std::string&) { } }; }\n',
}

HARNESS = r'''
#include "limiter.cpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#ifndef LIVE
static void void_dxvk_set_frame_rate(double) { std::abort(); }
#endif

// Commands in order: env=X, new (a presenter), target=X, live=X, frames=N,W (N frames of W microseconds of work each).
// Prints the interval of every frame in microseconds.
int main(int argc, char** argv) {
  using Clock = dxvk::high_resolution_clock;
  std::unique_ptr<dxvk::FpsLimiter> limiter;
  auto last = Clock::now();
  for (int i = 1; i < argc; i++) {
    const char* value = std::strchr(argv[i], '=');
    std::string name(argv[i], value ? size_t(value - argv[i]) : std::strlen(argv[i]));
    value = value ? value + 1 : "";
    if (name == "env") dxvk::env::rate = value;
    else if (name == "new") limiter = std::make_unique<dxvk::FpsLimiter>();
    else if (name == "target") limiter->setTargetFrameRate(std::atof(value), 3);
    else if (name == "live") void_dxvk_set_frame_rate(std::atof(value));
    else if (name == "frames") {
      long work = std::atol(std::strchr(value, ',') + 1);
      for (int n = std::atoi(value); n > 0; n--) {
        Clock::time += std::chrono::microseconds(work);
        limiter->delay();
        std::printf("%.3f ", std::chrono::duration<double, std::micro>(Clock::now() - last).count());
        last = Clock::now();
      }
    } else return 2;
  }
}
'''


def overlay_steps():
    """The replace() calls of build_dxvk.main for the limiter and the export list, run alone. The texts they leave."""
    tree = ast.parse(Path(build_dxvk.__file__).read_text(encoding="utf-8"))
    steps = [node for node in ast.walk(tree) if isinstance(node, ast.Expr) and isinstance(node.value, ast.Call)
             and getattr(node.value.func, "id", "") == "replace"
             and any(isinstance(part, ast.Constant) and part.value in (LIMITER, SYMBOLS) for part in ast.walk(node.value.args[0]))]
    steps.sort(key=lambda node: node.lineno)
    build_dxvk.OVERLAY_TEXT.clear()
    exec(compile(ast.Module(steps, []), "build_dxvk.py", "exec"), vars(build_dxvk))
    texts = {name: build_dxvk.OVERLAY_TEXT[build_dxvk.WORK / name] for name in (LIMITER, SYMBOLS)}
    build_dxvk.OVERLAY_TEXT.clear()
    return texts


@unittest.skipUnless((build_dxvk.SOURCE / LIMITER).is_file(), "DXVK sources missing: python tools/fetch_sources.py")
class FrameRateTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.texts = overlay_steps()
        env, linker = environment("x64")
        upstream = (build_dxvk.SOURCE / LIMITER).read_text(encoding="utf-8")
        for name, text, flags in (("upstream", upstream, []), ("overlay", cls.texts[LIMITER], ["/DLIVE"])):
            folder = OUT / name
            header = (build_dxvk.SOURCE / LIMITER).with_suffix(".h").read_text(encoding="utf-8")
            for path, content in {**HEADERS, "util_fps_limiter.h": header, "limiter.cpp": text, "probe.cpp": HARNESS}.items():
                (folder / path).parent.mkdir(parents=True, exist_ok=True)
                (folder / path).write_text(content, encoding="utf-8")
            for command in ([linker.parent / "cl.exe", "/nologo", "/O2", "/std:c++17", "/EHsc", "/D_CRT_SECURE_NO_WARNINGS",
                             *flags, "/c", "probe.cpp", "/Foprobe.obj"],
                            [linker, "/nologo", "probe.obj", "/OUT:probe.exe"]):
                result = subprocess.run([str(part) for part in command], cwd=folder, env=env, capture_output=True, timeout=120)
                if result.returncode:
                    raise AssertionError((result.stdout + result.stderr).decode(errors="replace"))

    def frames(self, *commands, build="overlay"):
        result = subprocess.run([str(OUT / build / "probe.exe"), *commands], capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        return [float(value) for value in result.stdout.split()]

    def paced(self, intervals, rate):
        self.assertTrue(intervals)
        for interval in intervals:
            self.assertAlmostEqual(interval, 1e6 / rate, delta=0.01)

    def test_without_a_call_it_is_upstream(self):
        for env in ("", "60", "30", "-60", "junk"):
            for target in ("0", "50", "-60"):
                for work in ("2000", "16000", "40000"):
                    commands = (f"env={env}", "new", f"frames=20,{work}", f"target={target}", f"frames=200,{work}")
                    with self.subTest(commands=commands):
                        self.assertEqual(self.frames(*commands), self.frames(*commands, build="upstream"))

    def test_a_new_rate_holds_from_the_next_frames(self):
        got = self.frames("env=60", "new", "frames=30,2000", "live=30", "frames=30,2000", "live=45", "frames=30,2000",
                          "live=120", "frames=30,2000", "live=60", "frames=30,2000")
        self.paced(got[1:30], 60)
        # The frame after a change still ends where the old rate had put it.
        for start, rate, before in ((30, 30, 60), (60, 45, 30), (90, 120, 45), (120, 60, 120)):
            self.paced(got[start:start + 1], before)
            self.paced(got[start + 1:start + 30], rate)

    def test_it_limits_a_game_started_without_a_limit(self):
        got = self.frames("new", "frames=10,2000", "live=40", "frames=20,2000")
        self.paced(got[:10], 500)
        self.paced(got[11:], 40)

    def test_a_new_presenter_and_a_new_target_keep_it(self):
        self.paced(self.frames("env=60", "new", "live=30", "new", "frames=20,2000")[1:], 30)
        self.paced(self.frames("new", "live=30", "frames=5,2000", "target=60", "frames=20,2000")[1:], 30)

    def test_slower_frames_are_not_delayed(self):
        self.paced(self.frames("env=60", "new", "live=30", "frames=20,50000"), 20)

    def test_the_bridge_finds_the_export(self):
        self.assertIn("void_dxvk_set_frame_rate;", self.texts[SYMBOLS])
        self.assertIn('dlsym(library,"void_dxvk_set_frame_rate")', (ROOT / "dxvk/bridge.cpp").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
