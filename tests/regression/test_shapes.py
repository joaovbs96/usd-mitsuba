# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: gprims, tessellated shapes, mesh files, merge, curves and
instances."""

import math

from pxr import Gf, Sdf, UsdGeom

import usd_scene_import_test as t
import regression_support as r


class BasicShapesTest(r.SceneTestCase):
    scene_name = "shape_basic"

    def test_gprims_and_tessellated_shapes(self):
        self.assertTrue(self.shape("Box").IsA(UsdGeom.Cube))
        ball = self.shape("Ball")
        self.assertTrue(ball.IsA(UsdGeom.Sphere))
        self.assertAlmostEqual(UsdGeom.Sphere(ball).GetRadiusAttr().Get(), 0.5)
        self.assertVecClose(self.local_matrix(ball).ExtractTranslation(), (0, 2, 0))
        disk = UsdGeom.Mesh(self.shape("Disk"))
        self.assertEqual(len(disk.GetFaceVertexCountsAttr().Get()), 64)
        self.assertTrue(self.shape("Tube").IsA(UsdGeom.Mesh))

    def test_flip_normals_makes_the_prim_left_handed(self):
        floor = UsdGeom.Mesh(self.shape("Floor"))
        self.assertEqual(floor.GetOrientationAttr().Get(), UsdGeom.Tokens.leftHanded)


class TexturedSphereTest(r.SceneTestCase):
    """A UsdGeomSphere has no texture coordinates: a sphere whose material reads
    them is a mesh with Mitsuba's sphere uv (u = phi / 2 pi from +x towards +y,
    v = theta / pi from the +z pole), stored as st = (u, 1 - v)."""

    scene_name = "shape_textured_sphere"

    def test_an_untextured_sphere_stays_a_sphere(self):
        self.assertTrue(self.shape("Plain").IsA(UsdGeom.Sphere))

    def test_a_textured_sphere_is_a_mesh_with_faceVarying_st(self):
        prim = self.shape("Textured")
        self.assertTrue(prim.IsA(UsdGeom.Mesh))
        mesh = UsdGeom.Mesh(prim)
        st = UsdGeom.PrimvarsAPI(mesh).GetPrimvar("st")
        self.assertEqual(st.GetInterpolation(), UsdGeom.Tokens.faceVarying)
        self.assertEqual(len(st.Get()), len(mesh.GetFaceVertexIndicesAttr().Get()))
        # The centre and radius are in the points, to_world on the prim.
        self.assertVecClose(self.local_matrix(prim).ExtractTranslation(), (-1, 0, 0))
        for p in mesh.GetPointsAttr().Get():
            self.assertAlmostEqual((Gf.Vec3d(p) - Gf.Vec3d(1, 2, 3)).GetLength(), 0.5, places=5)

    def test_the_st_of_each_corner_is_mitsubas_sphere_uv(self):
        mesh = UsdGeom.Mesh(self.shape("Textured"))
        points = mesh.GetPointsAttr().Get()
        indices = mesh.GetFaceVertexIndicesAttr().Get()
        counts = mesh.GetFaceVertexCountsAttr().Get()
        st = UsdGeom.PrimvarsAPI(mesh).GetPrimvar("st").Get()
        normals = mesh.GetNormalsAttr().Get()
        self.assertEqual(mesh.GetNormalsInterpolation(), UsdGeom.Tokens.faceVarying)
        at = 0
        for count in counts:
            us = [st[at + k][0] for k in range(count)]
            for k in range(count):
                d = (Gf.Vec3d(points[indices[at + k]]) - Gf.Vec3d(1, 2, 3)) / 0.5
                self.assertVecClose(normals[at + k], d, tol=1e-5)
                self.assertAlmostEqual(st[at + k][1], 1 - math.acos(max(-1, min(1, d[2]))) / math.pi,
                                       places=5)
                if abs(d[2]) > 1 - 1e-6:
                    continue  # a pole: the middle u of its triangle
                u = math.atan2(d[1], d[0]) / (2 * math.pi) % 1
                # The corners of a face on the seam at phi = 0 take u = 1.
                if u < 1e-6 and max(us) > 0.5:
                    u = 1
                self.assertAlmostEqual(us[k], u, places=5)
            at += count


class MeshFilesTest(r.SceneTestCase):
    scene_name = "shape_meshes"

    def test_ply_colours_and_attributes_become_primvars(self):
        mesh = self.shape("Coloured")
        api = UsdGeom.PrimvarsAPI(mesh)
        colors = api.GetPrimvar("displayColor")
        self.assertEqual(colors.GetInterpolation(), UsdGeom.Tokens.faceVarying)
        self.assertVecClose(colors.Get()[0], (1, 0, 0))
        temperature = api.GetPrimvar("vertex_temperature")
        self.assertEqual(temperature.GetTypeName(), Sdf.ValueTypeNames.FloatArray)
        self.assertVecClose(temperature.Get(), (0, 0.25, 0.5, 1))
        flow = api.GetPrimvar("vertex_flow")
        self.assertEqual(flow.GetTypeName(), Sdf.ValueTypeNames.Color3fArray)
        self.assertVecClose(flow.Get()[2], (0, 0, 1))

    def test_face_normals_are_one_per_face(self):
        mesh = UsdGeom.Mesh(self.shape("Coloured"))
        self.assertEqual(mesh.GetNormalsInterpolation(), UsdGeom.Tokens.uniform)
        self.assertEqual(len(mesh.GetNormalsAttr().Get()), 1)

    def test_obj_and_serialized(self):
        quad = UsdGeom.Mesh(self.shape("Quad"))
        self.assertEqual(len(quad.GetPointsAttr().Get()), 4)
        self.assertEqual(len(UsdGeom.Mesh(self.shape("Second")).GetPointsAttr().Get()), 3)


class MergeTest(r.SceneTestCase):
    scene_name = "shape_merge"

    def test_the_children_are_imported_with_their_own_bsdfs_and_transforms(self):
        names = [p.GetName() for p in self.prim("/Scene/Shapes").GetChildren()]
        self.assertEqual(names, ["Left", "Right", "obj_0"])
        self.assertEqual(self.material_of("Left").GetPath(), "/Scene/Materials/Red")
        self.assertEqual(self.material_of("Right").GetPath(), "/Scene/Materials/Red")
        self.assertVecClose(r.value(self.surface("obj_0"), "base_color"), (0.1, 0.1, 0.8))
        self.assertVecClose(self.local_matrix(self.shape("Right")).ExtractTranslation(),
                            (1.5, 0, 0))

    def test_merge_needs_no_warning(self):
        self.assertNotIn("merge", self.dropped())


class CurvesTest(r.SceneTestCase):
    scene_name = "shape_curves"

    def curves(self, name):
        prim = self.shape(name)
        self.assertTrue(prim.IsA(UsdGeom.BasisCurves))
        return UsdGeom.BasisCurves(prim)

    def test_bspline_curves_keep_their_control_points_and_diameters(self):
        c = self.curves("Hair")
        self.assertEqual(c.GetTypeAttr().Get(), UsdGeom.Tokens.cubic)
        self.assertEqual(c.GetBasisAttr().Get(), UsdGeom.Tokens.bspline)
        self.assertEqual(c.GetWrapAttr().Get(), UsdGeom.Tokens.nonperiodic)
        self.assertEqual(list(c.GetCurveVertexCountsAttr().Get()), [5, 4])
        self.assertEqual(c.GetWidthsInterpolation(), UsdGeom.Tokens.vertex)
        widths = c.GetWidthsAttr().Get()
        self.assertAlmostEqual(widths[0], 0.2, places=6)
        self.assertAlmostEqual(widths[4], 0.04, places=6)
        self.assertVecClose(r.value(self.surface("Hair"), "base_color"), (0.3, 0.2, 0.1))

    def test_a_uniform_scale_stays_on_the_prim_and_divides_the_widths(self):
        c = self.curves("Scaled")
        self.assertEqual(c.GetTypeAttr().Get(), UsdGeom.Tokens.linear)
        self.assertEqual(list(c.GetCurveVertexCountsAttr().Get()), [2, 3])
        self.assertAlmostEqual(c.GetWidthsAttr().Get()[0], 0.1, places=6)
        # The rendered width is 2 * 0.1 again after the prim's scale of 2.
        xf = self.local_matrix(c.GetPrim())
        self.assertAlmostEqual(xf.TransformDir(Gf.Vec3d(1, 0, 0)).GetLength(), 2, places=9)

    def test_a_non_uniform_scale_is_baked_into_the_points(self):
        c = self.curves("Baked")
        self.assertFalse(c.GetXformOpOrderAttr().HasAuthoredValue())
        self.assertVecClose(c.GetPointsAttr().Get()[1], (0, 3, 0))
        self.assertAlmostEqual(c.GetWidthsAttr().Get()[0], 0.2, places=6)

    def test_the_extent_includes_the_widths(self):
        extent = self.curves("Baked").GetExtentAttr().Get()
        self.assertAlmostEqual(extent[0][0], -0.2, places=6)


class InstancesTest(r.SceneTestCase):
    scene_name = "shape_instances"

    def test_instances_reference_a_class_prototype(self):
        proto = self.prim("/Scene/Prototypes/Pair")
        self.assertEqual(proto.GetSpecifier(), Sdf.SpecifierClass)
        for name in ("A", "B"):
            prim = self.shape(name)
            self.assertTrue(prim.IsInstanceable())
        self.assertVecClose(self.local_matrix(self.shape("B")).ExtractTranslation(), (0, 2, 0))


if __name__ == "__main__":
    t.run()
