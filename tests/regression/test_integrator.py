# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: what the converter reads of the integrator."""

from pxr import Sdf

import usd_scene_import_test as t
import regression_support as r


class HideEmittersTest(r.SceneTestCase):
    scene_name = "integrator_hide_emitters"

    def test_hide_emitters_hides_the_domes_from_the_camera(self):
        settings = self.prim("/Scene/Render/Settings")
        attribute = settings.GetAttribute("prism:domeLightCameraVisibility")
        self.assertTrue(attribute.HasAuthoredValue())
        self.assertEqual(attribute.GetTypeName(), Sdf.ValueTypeNames.Bool)
        self.assertFalse(attribute.Get())

    def test_the_warning_names_the_setting(self):
        self.assertIn("prism:domeLightCameraVisibility", self.dropped())


def max_depth_attribute(test):
    return test.prim("/Scene/Render/Settings").GetAttribute("prism:paths:maxDepth")


class MaxDepthTest(r.SceneTestCase):
    scene_name = "integrator_max_depth"

    def test_max_depth_is_authored_unchanged_as_an_int_hint(self):
        attribute = max_depth_attribute(self)
        self.assertEqual(attribute.GetTypeName(), Sdf.ValueTypeNames.Int)
        self.assertEqual(attribute.Get(), 5)

    def test_the_note_names_the_hint_and_is_not_a_dropped_element(self):
        self.assertIn("prism:paths:maxDepth", self.notes())
        self.assertNotIn("prism:paths:maxDepth", self.dropped())
        self.assertIn("only max_depth is carried over", self.dropped())


class NestedMaxDepthTest(r.SceneTestCase):
    scene_name = "integrator_hide_emitters"

    def test_the_nested_integrators_max_depth_is_used(self):
        self.assertEqual(max_depth_attribute(self).Get(), 8)


class UnlimitedMaxDepthTest(r.SceneTestCase):
    scene_name = "integrator_max_depth_unlimited"

    def test_an_unlimited_depth_authors_no_hint(self):
        self.assertFalse(max_depth_attribute(self).IsValid())
        self.assertNotIn("prism:paths:maxDepth", self.dropped())


class DefaultMaxDepthTest(r.SceneTestCase):
    scene_name = "integrator_default_depth"

    def test_no_max_depth_authors_no_hint(self):
        self.assertFalse(max_depth_attribute(self).IsValid())


class NoIntegratorTest(r.SceneTestCase):
    scene_name = "sensor_perspective"

    def test_domes_stay_visible_without_hide_emitters(self):
        settings = self.prim("/Scene/Render/Settings")
        self.assertFalse(settings.GetAttribute("prism:domeLightCameraVisibility").IsValid())


if __name__ == "__main__":
    t.run()
