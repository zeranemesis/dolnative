"""Exercise the launcher CPU probe without executing instructions of the simulated CPUs."""
import os
import pathlib
import shutil
import subprocess
import sys
import unittest
import unittest.mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
import dolnative
import pc


class Profiles(unittest.TestCase):
    def test_features(self):
        compiler = shutil.which("clang-cl") or r"C:\Program Files\LLVM\bin\clang-cl.exe"
        probe = pathlib.Path(dolnative.ROOT) / "tools" / "cpu_profile.c"
        for flags, expected in [
            (["-march=x86-64"], "sse2"),
            (["-mavx2", "-mno-fma"], "sse2"),
            (["-march=haswell"], "avx2"),
            (["-march=skylake-avx512", "-mno-avx512vl"], "avx2"),
            (["-march=skylake-avx512"], "avx512"),
        ]:
            with self.subTest(flags=flags):
                output = subprocess.check_output(
                    [compiler, "--driver-mode=gcc", *flags, "-E", "-P", probe], text=True)
                self.assertEqual(output.strip(), expected)

    def test_processors(self):
        """a process held to two processors knows it, and what it starts too"""
        code = ("import ctypes, subprocess, sys, pc; k = ctypes.WinDLL('kernel32'); k.GetCurrentProcess.restype = ctypes.c_void_p; "
                "assert len(sys.argv) > 1 or k.SetProcessAffinityMask(ctypes.c_void_p(k.GetCurrentProcess()), ctypes.c_size_t(3)); "
                "print(pc.processors(), flush=True); len(sys.argv) > 1 or subprocess.run([sys.executable, '-c', sys.orig_argv[2], 'again'])")
        many = min(2, os.cpu_count())
        tools = str(pathlib.Path(dolnative.ROOT) / "tools")
        output = subprocess.check_output([sys.executable, "-c", code], text=True, env=dict(os.environ, PYTHONPATH=tools))
        self.assertEqual(output.split(), [str(many)] * 2)
        self.assertEqual(pc.processors(), os.cpu_count())
        gb = 1 << 30
        for cores, memory, jobs in [(1, 4, 1), (2, 3, 2), (2, 4, 2), (4, 4, 2), (4, 8, 4), (8, 8, 4), (16, 16, 8), (24, 64, 24)]:
            with self.subTest(cores=cores, memory=memory):
                self.assertEqual(pc.link_jobs(cores, memory * gb), jobs)

    def test_asked(self):
        known = dolnative.host_cpu_profile()
        for asked, expected in [("sse2", "sse2"), ("avx2", "avx2"), ("pentium", known)]:
            with self.subTest(asked=asked), unittest.mock.patch.dict(os.environ, DOLN_CPU=asked):
                self.assertEqual(dolnative.host_cpu_profile(), expected)


if __name__ == "__main__":
    unittest.main()
