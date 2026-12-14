# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: perspective, thin lens and orthographic sensors."""

import math

from pxr import Gf, UsdGeom, UsdRender

import usd_scene_import_test as t
import regression_support as r


def camera(stage, name):
    return UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/" + name))


class PerspectiveTest(r.SceneTestCase):
    scene_name = "sensor_perspective"

    def test_fov_along_x_sets_the_focal_length_of_a_36_mm_aperture(self):
        c = camera(self.stage, "FovX")
        self.assertEqual(c.GetProjectionAttr().Get(), UsdGeom.Tokens.perspective)
        self.assertAlmostEqual(c.GetHorizontalApertureAttr().Get(), 36, places=4)
        self.assertAlmostEqual(c.GetFocalLengthAttr().Get(), 18 / math.tan(math.radians(22.5)),
                               places=3)
        self.assertAlmostEqual(c.GetVerticalApertureAttr().Get(), 36 * 480 / 640, places=4)
        self.assertVecClose(c.GetClippingRangeAttr().Get(), (0.1, 100), tol=1e-6)

    def test_fov_along_y(self):
        c = camera(self.stage, "FovY")
        vertical = c.GetVerticalApertureAttr().Get()
        self.assertAlmostEqual(vertical, 18, places=4)
        self.assertAlmostEqual(c.GetFocalLengthAttr().Get(),
                               vertical / 2 / math.tan(math.radians(15)), places=3)

    def test_thin_lens_has_focus_distance_and_f_stop(self):
        c = camera(self.stage, "Lens")
        self.assertAlmostEqual(c.GetFocusDistanceAttr().Get(), 4, places=6)
        # f-stop = focal length / (20 * aperture radius): USD lens values are mm.
        self.assertAlmostEqual(c.GetFStopAttr().Get(), c.GetFocalLengthAttr().Get() / 1.0,
                               places=4)

    def test_the_first_sensor_drives_the_render_settings(self):
        settings = UsdRender.Settings(self.prim("/Scene/Render/Settings"))
        self.assertEqual(tuple(settings.GetResolutionAttr().Get()), (640, 480))
        self.assertEqual(settings.GetCameraRel().GetTargets()[0], "/Scene/Cameras/FovX")


class OrthographicTest(r.SceneTestCase):
    scene_name = "sensor_orthographic"

    def test_the_window_is_the_scaled_unit_square_of_the_film_aspect(self):
        c = camera(self.stage, "Top")
        self.assertEqual(c.GetProjectionAttr().Get(), UsdGeom.Tokens.orthographic)
        # USD orthographic apertures are tenths of a scene unit: 6 x 3 units.
        self.assertAlmostEqual(c.GetHorizontalApertureAttr().Get(), 60, places=4)
        self.assertAlmostEqual(c.GetVerticalApertureAttr().Get(), 30, places=4)

    def test_near_clip_is_scaled_by_the_z_scale_and_the_depth_range_kept(self):
        near, far = camera(self.stage, "Top").GetClippingRangeAttr().Get()
        self.assertAlmostEqual(near, 1.0, places=5)   # 0.5 * 2
        self.assertAlmostEqual(far, 20.5, places=4)   # 1 + (20 - 0.5)

    def test_the_camera_looks_down_from_its_origin_without_scale(self):
        xf = self.local_matrix(self.prim("/Scene/Cameras/Top"))
        self.assertVecClose(xf.Transform(Gf.Vec3d(0, 0, 0)), (0, 10, 0), tol=1e-9)
        self.assertVecClose(xf.TransformDir(Gf.Vec3d(0, 0, -1)), (0, -1, 0), tol=1e-9)

    def test_a_window_with_another_aspect_than_the_film_is_kept_with_a_warning(self):
        c = camera(self.stage, "Stretched")
        self.assertAlmostEqual(c.GetHorizontalApertureAttr().Get(), 40, places=4)
        self.assertAlmostEqual(c.GetVerticalApertureAttr().Get(), 20, places=4)
        self.assertIn("aspect ratio is not the film's", self.dropped())


if __name__ == "__main__":
    t.run()
