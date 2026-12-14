# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: emitters, <default>/$name, <include>, refs, notes about
render settings, Mitsuba 0.5 files; and the suite's own completeness."""

import os
import tempfile
import unittest

from pxr import Tf, UsdGeom, UsdLux

import usd_scene_import_test as t
import regression_support as r
from regression_support import value


class EmittersTest(r.SceneTestCase):
    scene_name = "emitter_lights"

    def test_lights(self):
        lights = {p.GetName(): p for p in self.prim("/Scene/Lights").GetChildren()}
        self.assertTrue(lights["Bulb"].IsA(UsdLux.SphereLight))
        self.assertTrue(lights["Spot"].HasAPI(UsdLux.ShapingAPI))
        self.assertTrue(lights["Sun"].IsA(UsdLux.DistantLight))
        self.assertTrue(lights["Ambient"].IsA(UsdLux.DomeLight))
        env = UsdLux.DomeLight(lights["Environment"])
        self.assertEqual(env.GetTextureFileAttr().Get().path, "../../data/textures/sky.hdr")
        self.assertAlmostEqual(UsdLux.LightAPI(env).GetIntensityAttr().Get(), 2)

    def test_area_emitters_are_emissive_materials(self):
        s = self.surface("Panel")
        self.assertAlmostEqual(value(s, "emission_luminance"), r.luminance((5, 5, 4)), places=4)
        self.assertGreater(value(self.surface("Glow"), "emission_luminance"), 0)


class StructureTest(r.SceneTestCase):
    scene_name = "file_structure"

    def test_defaults_and_includes(self):
        ball = UsdGeom.Sphere(self.shape("UsesInclude"))
        self.assertAlmostEqual(ball.GetRadiusAttr().Get(), 3)
        self.assertEqual(self.material_of("UsesInclude").GetPath(), "/Scene/Materials/Included")
        self.assertVecClose(value(self.surface("UsesInclude"), "base_color"), (0.25, 0.5, 0.75))
        self.assertEqual(self.material_of("NoBsdf").GetPath(), "/Scene/Materials/Default")

    def test_render_settings_elements_are_noted_once_each(self):
        dropped = self.dropped()
        for tag in ("integrator", "sampler", "rfilter"):
            self.assertEqual(dropped.count("<%s> element" % tag), 1, tag)

    def test_unreadable_values_of_settings_that_are_not_imported_are_dropped(self):
        for tag in ("integrator", "sampler", "rfilter"):
            self.assertIn("is dropped (its <%s> is not imported)" % tag, self.dropped())

    def test_an_unreadable_value_of_an_imported_element_refuses_the_file(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "unset.xml")
            with open(path, "w") as f:
                f.write('<scene version="3.0.0"><shape type="sphere">'
                        '<float name="radius" value="$size"/></shape></scene>')
            with self.assertRaises(Tf.ErrorException) as context:
                t.open_stage(path)
            self.assertIn("malformed number", str(context.exception))

    def test_plugin_names_are_read_regardless_of_case(self):
        self.assertTrue(UsdGeom.Cube(self.shape("Capitalised")))
        self.assertNotEqual(self.material_of("Capitalised").GetPath().name, "Default")


class LegacyTest(r.SceneTestCase):
    scene_name = "file_legacy"

    def test_old_names_are_upgraded(self):
        self.assertVecClose(value(self.surface("Board"), "base_color"), (0.6, 0.6, 0.6))
        self.assertEqual(UsdGeom.Mesh(self.shape("Board")).GetOrientationAttr().Get(),
                         UsdGeom.Tokens.leftHanded)
        # A Mitsuba 0.x conductor without a material is copper.
        self.assertEqual(value(self.surface("Penny"), "base_metalness"), 1)
        camera = UsdGeom.Camera(self.prim("/Scene/Cameras/perspective_0"))
        self.assertTrue(camera)


class SuiteTest(unittest.TestCase):
    def test_every_scene_has_a_golden_file_and_every_golden_file_a_scene(self):
        scenes = {f[:-4] for f in os.listdir(r.SCENES) if f.endswith(".xml")}
        goldens = {f[:-5] for f in os.listdir(r.GOLDEN) if f.endswith(".usda")}
        if not t.update_golden_requested():
            self.assertEqual(scenes, goldens)

    def test_every_scene_has_a_test_case(self):
        import test_bsdfs, test_integrator, test_media, test_sensors, test_shapes, test_textures
        modules = [test_bsdfs, test_integrator, test_media, test_sensors, test_shapes, test_textures]
        covered = set()
        for module in modules + [__import__(__name__)]:
            for item in vars(module).values():
                name = getattr(item, "scene_name", None)
                if isinstance(item, type) and name:
                    covered.add(name)
        scenes = {f[:-4] for f in os.listdir(r.SCENES) if f.endswith(".xml")}
        self.assertEqual(scenes, covered)


if __name__ == "__main__":
    t.run()
