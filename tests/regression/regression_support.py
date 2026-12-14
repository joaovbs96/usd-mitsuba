# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Shared code of the regression tests: each scene in scenes/ is converted with
the plugin, flattened, and compared with golden/<scene>.usda; the test files add
assertions on the values that matter for each feature.

The comparison ignores the last digits of non-integer numbers (platforms round
some maths differently) and replaces the tests folder with ${TESTS}, so the
golden files do not depend on the checkout. Set USD_SCENE_IMPORT_UPDATE_GOLDEN=1
to rewrite the golden files instead of comparing (see CONTRIBUTING.md)."""

import math
import os
import unittest

from pxr import Usd, UsdGeom, UsdShade

import usd_scene_import_test as t

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.dirname(HERE)
SCENES = os.path.join(HERE, "scenes")
GOLDEN = os.path.join(HERE, "golden")


def scene(name):
    return os.path.join(SCENES, name + ".xml")


def golden(name):
    return os.path.join(GOLDEN, name + ".usda")


def normalised_usda(name):
    """The flattened stage of a scene with the tests folder (which holds the
    scenes and the shared textures) as ${TESTS}: flattening makes asset paths
    absolute."""
    text = t.flattened_usda(scene(name))
    for folder in {TESTS, TESTS.replace(os.sep, "/")}:
        text = text.replace(folder, "${TESTS}")
    return text


def luminance(rgb):
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


class SceneTestCase(t.StageTestCase):
    """A test case for one scene: `scene_name` names scenes/<name>.xml."""

    scene_name = None

    @classmethod
    def setUpClass(cls):
        if cls.scene_name is None:
            raise unittest.SkipTest("the base class has no scene")
        cls.stage = t.open_stage(scene(cls.scene_name))

    def test_matches_the_golden_file(self):
        self.assertGoldenText(normalised_usda(self.scene_name), golden(self.scene_name))

    # ---- helpers

    def prim(self, path):
        prim = self.stage.GetPrimAtPath(path)
        self.assertTrue(prim, path)
        return prim

    def shape(self, name):
        return self.prim("/Scene/Shapes/" + name)

    def material_of(self, shape_name):
        return UsdShade.MaterialBindingAPI(self.shape(shape_name)).ComputeBoundMaterial()[0]

    def surface(self, shape_name):
        material = self.material_of(shape_name)
        return UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())

    def dropped(self):
        return " | ".join(self.stage.GetRootLayer().customLayerData["mitsuba"].get("dropped", []))

    def notes(self):
        return " | ".join(self.stage.GetRootLayer().customLayerData["mitsuba"].get("notes", []))

    def local_matrix(self, prim):
        return UsdGeom.Xformable(prim).GetLocalTransformation(Usd.TimeCode.Default())


def value(shader, name):
    inp = shader.GetInput(name)
    return inp.Get() if inp else None


def source(shader, name):
    """The shader connected to an input, or None."""
    inp = shader.GetInput(name)
    if not inp:
        return None
    sources = inp.GetConnectedSources()[0]
    return UsdShade.Shader(sources[0].source.GetPrim()) if sources else None


def shader_id(shader):
    return shader.GetIdAttr().Get()


def shaders_in(material):
    """Every shader node under a material."""
    return [UsdShade.Shader(p) for p in Usd.PrimRange(material.GetPrim())
            if p.IsA(UsdShade.Shader)]


def beckmann_to_ggx(alpha):
    return alpha / 1.1
