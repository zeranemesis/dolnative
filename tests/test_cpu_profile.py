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

    def test_asked(self):
        known = dolnative.host_cpu_profile()
        for asked, expected in [("sse2", "sse2"), ("avx2", "avx2"), ("pentium", known)]:
            with self.subTest(asked=asked), unittest.mock.patch.dict(os.environ, DOLN_CPU=asked):
                self.assertEqual(dolnative.host_cpu_profile(), expected)


if __name__ == "__main__":
    unittest.main()
