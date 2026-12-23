"""tests/zones/tour.py: what flaws() finds in made-up pictures, and nothing in a good one."""
import os
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "zones"))
import tour


class Flaws(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.scene = np.random.default_rng(1).integers(40, 200, (90, 160, 3)).repeat(10, 0).repeat(10, 1).astype(np.uint8)

    def save(self, name, a):
        p = os.path.join(self.dir.name, name + ".png")
        Image.fromarray(a).save(p)
        return p

    def flaws(self, wide, burst=()):
        return tour.flaws(self.save("fit", self.scene[:, 200:1400]), self.save("wide", wide),
                          [self.save(f"b{i}", b) for i, b in enumerate(burst)])

    def test_good(self):
        self.assertEqual(self.flaws(self.scene, [self.scene] * 5), "")

    def test_black_side(self):
        self.scene[:, :200] = 0
        self.assertEqual(self.flaws(self.scene), "COTE NOIR gauche")

    def test_empty(self):
        wide = self.scene.copy()
        wide[:, 1400:] = 26
        self.assertEqual(self.flaws(wide), "COTE VIDE droite")
        self.scene[60:] = 26
        self.assertEqual(self.flaws(self.scene), "IMAGE VIDE 4:3, IMAGE VIDE large")

    def test_smeared_side(self):
        wide = self.scene.copy()
        wide[:, 1400:] = wide[:, 1399:1400]
        self.assertEqual(self.flaws(wide), "COTE PROLONGE droite")

    def test_seam(self):
        smooth = np.linspace(40, 200, 1600)[None, :, None].repeat(900, 0).repeat(3, 2).astype(np.uint8)
        self.assertEqual(self.flaws(smooth), "")
        smooth[:, :200] = np.linspace(200, 90, 200)[None, :, None].astype(np.uint8)
        self.assertEqual(self.flaws(smooth), "COUTURE gauche")

    def test_green(self):
        self.scene[-60:, :40] = 0, 255, 0
        self.assertIn("VERT", self.flaws(self.scene))

    def test_flicker(self):
        self.assertEqual(self.flaws(self.scene, [self.scene, self.scene, self.scene // 4, self.scene]), "CLIGNOTE")
        fade = [self.scene // k for k in (1, 2, 4, 8)]
        self.assertEqual(self.flaws(self.scene, fade), "")


if __name__ == "__main__":
    unittest.main()
