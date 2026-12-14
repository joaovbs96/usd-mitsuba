# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: homogeneous interior media of dielectrics as OpenPBR's
transmission volume, and the media that are not imported."""

import math

import usd_scene_import_test as t
import regression_support as r
from regression_support import value


def coefficients(surface):
    """OpenPBR's extinction and scattering: -ln(T) / d and S / d."""
    d = value(surface, "transmission_depth")
    color = value(surface, "transmission_color")
    scatter = value(surface, "transmission_scatter") or (0, 0, 0)
    return [-math.log(c) / d for c in color], [s / d for s in scatter]


class InteriorMediumTest(r.SceneTestCase):
    scene_name = "medium_interior"

    def test_the_medium_gets_its_own_material_named_after_both(self):
        self.assertEqual(self.material_of("Drop").GetPath(), "/Scene/Materials/Glass_Juice")
        # The same bsdf without a medium is the plain material.
        self.assertEqual(self.material_of("Fog").GetPath(), "/Scene/Materials/Glass")

    def test_extinction_scattering_and_phase_come_back_from_openpbrs_inputs(self):
        s = self.surface("Drop")
        # sigma_t (1, 2, 4) * scale 2 per scene unit; the depth is 1 / max.
        self.assertAlmostEqual(value(s, "transmission_depth"), 1 / 8.0, places=7)
        self.assertAlmostEqual(value(s, "transmission_color")[2], math.exp(-1), places=6)
        sigma_t, sigma_s = coefficients(s)
        self.assertVecClose(sigma_t, (2, 4, 8), tol=1e-4)
        self.assertVecClose(sigma_s, (1, 1, 8), tol=1e-4)  # albedo (0.5, 0.25, 1)
        self.assertAlmostEqual(value(s, "transmission_scatter_anisotropy"), 0.3, places=6)
        self.assertEqual(value(s, "transmission_weight"), 1)

    def test_an_absorbing_medium_has_no_scatter(self):
        s = self.surface("Bottle")
        self.assertAlmostEqual(value(s, "transmission_depth"), 2, places=6)
        self.assertIsNone(value(s, "transmission_scatter"))
        sigma_t, _ = coefficients(s)
        self.assertVecClose(sigma_t, (0.5, 0.5, 0.5), tol=1e-5)

    def test_media_that_cannot_be_imported_are_reported(self):
        dropped = self.dropped()
        self.assertIn("only inside a dielectric or roughdielectric", dropped)
        self.assertIn("an exterior medium is not imported", dropped)
        self.assertIn("a heterogeneous medium is not imported", dropped)
        self.assertIsNone(value(self.surface("Wall"), "transmission_depth"))


class LegacyMediumTest(r.SceneTestCase):
    scene_name = "medium_legacy"

    def test_absorption_and_scattering_coefficients(self):
        s = self.surface("Marble")
        sigma_t, sigma_s = coefficients(s)
        self.assertVecClose(sigma_t, (1, 1, 1), tol=1e-5)
        self.assertVecClose(sigma_s, (0.9, 0.8, 0.7), tol=1e-5)
        self.assertNotIn("medium", self.dropped())


if __name__ == "__main__":
    t.run()
