"""Exercise the launcher CPU probe without executing instructions of the simulated CPUs."""
import pathlib
import shutil
import subprocess
import sys
import unittest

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


if __name__ == "__main__":
    unittest.main()
