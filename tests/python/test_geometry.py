# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Shapes, instancing, cameras, render settings and the authored structure of
the fixture scenes, and golden files of the flattened stages."""

import math
import os
import unittest

from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdRender, UsdShade

import usd_scene_import_test as t


def world_position(prim, point=(0, 0, 0)):
    xf = UsdGeom.Xformable(prim).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
    return xf.Transform(Gf.Vec3d(*point))


class ShapesFixtureTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("shapes.xml"))

    def prim(self, path):
        prim = self.stage.GetPrimAtPath(path)
        self.assertTrue(prim, path)
        return prim

    def test_layout(self):
        self.assertEqual(self.stage.GetDefaultPrim().GetPath(), "/Scene")
        children = [p.GetName() for p in self.prim("/Scene/Shapes").GetChildren()]
        self.assertEqual(children, ["Floor", "Box", "sphere_0", "Ellipsoid", "disk_0",
                                    "cylinder_0", "Tri", "Quad", "Light", "Packed"])
        for name in ("Main", "Lens"):
            self.assertEqual(self.prim("/Scene/Cameras/" + name).GetTypeName(), "Camera")

    def test_shape_types(self):
        types = {p.GetName(): p.GetTypeName() for p in self.prim("/Scene/Shapes").GetChildren()}
        self.assertEqual(types["Box"], "Cube")           # exact under any affine map
        self.assertEqual(types["sphere_0"], "Sphere")    # a similarity: exact
        self.assertEqual(types["Ellipsoid"], "Mesh")     # a non-uniform scale: tessellated
        self.assertEqual(types["Floor"], "Mesh")
        self.assertEqual(types["disk_0"], "Mesh")
        self.assertEqual(types["cylinder_0"], "Mesh")
        sphere = UsdGeom.Sphere(self.prim("/Scene/Shapes/sphere_0"))
        self.assertEqual(sphere.GetRadiusAttr().Get(), 1.0)
        self.assertVecClose(world_position(sphere.GetPrim()), (2, 1, 0))
        cube = UsdGeom.Cube(self.prim("/Scene/Shapes/Box"))
        self.assertEqual(cube.GetSizeAttr().Get(), 2.0)

    def test_transforms_stay_local_on_the_prims(self):
        box = self.prim("/Scene/Shapes/Box")
        ops = UsdGeom.Xformable(box).GetOrderedXformOps()
        self.assertEqual(len(ops), 1)  # one transform op, not baked into points
        # translate after scale: (-2, 1, 0) is the box centre
        self.assertVecClose(world_position(box), (-2, 1, 0))
        # the 0.5 x 1 x 0.5 scale was applied first and the translation is not scaled
        self.assertVecClose(world_position(box, (1, 1, 1)), (-1.5, 2, 0.5))
        floor = UsdGeom.Mesh(self.prim("/Scene/Shapes/Floor"))
        points = floor.GetPointsAttr().Get()
        self.assertEqual([tuple(p) for p in points][:1], [(-1.0, -1.0, 0.0)])  # local, unit
        # the rectangle is rotated to lie on the XZ plane, scaled by 5
        corner = world_position(floor.GetPrim(), points[2])
        self.assertAlmostEqual(corner[1], 0.0, places=5)
        self.assertAlmostEqual(abs(corner[0]), 5.0, places=5)

    def test_rectangle_mesh(self):
        floor = UsdGeom.Mesh(self.prim("/Scene/Shapes/Floor"))
        self.assertEqual(list(floor.GetFaceVertexCountsAttr().Get()), [4])
        self.assertEqual(floor.GetSubdivisionSchemeAttr().Get(), "none")
        # a twosided bsdf: double sided
        self.assertTrue(floor.GetDoubleSidedAttr().Get())
        self.assertFalse(UsdGeom.Mesh(self.prim("/Scene/Shapes/Light")).GetDoubleSidedAttr().Get())
        st = UsdGeom.PrimvarsAPI(floor).GetPrimvar("st")
        self.assertTrue(st)
        self.assertEqual(len(st.Get()), 4)

    def test_flip_normals(self):
        tri = UsdGeom.Mesh(self.prim("/Scene/Shapes/Tri"))
        self.assertEqual(tri.GetOrientationAttr().Get(), "leftHanded")
        normals = tri.GetNormalsAttr().Get()
        # the triangle faces +z; flipped normals face -z
        self.assertTrue(all(n[2] < 0 for n in normals))
        quad = UsdGeom.Mesh(self.prim("/Scene/Shapes/Quad"))
        self.assertEqual(quad.GetOrientationAttr().Get(), "rightHanded")
        self.assertEqual(quad.GetNormalsInterpolation(), "uniform")  # face_normals
        self.assertEqual(len(quad.GetNormalsAttr().Get()), 1)

    def test_shapes_without_a_bsdf_share_the_default_grey_material(self):
        material = UsdShade.Material(self.prim("/Scene/Materials/Default"))
        self.assertTrue(material)
        shader = UsdShade.Shader(self.prim("/Scene/Materials/Default/Surface"))
        self.assertEqual(shader.GetIdAttr().Get(), "ND_open_pbr_surface_surfaceshader")
        self.assertEqual(tuple(shader.GetInput("base_color").Get()), (0.5, 0.5, 0.5))
        for prim in self.prim("/Scene/Shapes").GetChildren():
            bound = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
            # the area emitter's shape has its own emissive material, the floor its bsdf
            want = "/Scene/Materials/" + {"Light": "Light_Emission", "Floor": "Two"}.get(
                prim.GetName(), "Default")
            self.assertEqual(bound.GetPath(), want, prim.GetPath())

    def test_perspective_camera(self):
        camera = UsdGeom.Camera(self.prim("/Scene/Cameras/Main"))
        aspect = 320 / 240  # $res was substituted
        self.assertAlmostEqual(camera.GetHorizontalApertureAttr().Get(), 36.0, places=4)
        self.assertAlmostEqual(camera.GetVerticalApertureAttr().Get(), 36.0 / aspect, places=4)
        # fov 40 degrees on the y axis
        expected = 36.0 / aspect / 2 / math.tan(math.radians(20))
        self.assertAlmostEqual(camera.GetFocalLengthAttr().Get(), expected, places=3)
        near, far = camera.GetClippingRangeAttr().Get()
        self.assertAlmostEqual(near, 0.1, places=5)
        self.assertAlmostEqual(far, 10000, places=2)
        # looks from (0, 2, 8) at (0, 1, 0), +y up
        xf = UsdGeom.Xformable(camera.GetPrim()).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
        self.assertVecClose(xf.ExtractTranslation(), (0, 2, 8), tol=1e-5)
        forward = xf.TransformDir(Gf.Vec3d(0, 0, -1))
        want = Gf.Vec3d(0, -1, -8).GetNormalized()
        self.assertVecClose(forward, want, tol=1e-5)
        self.assertGreater(xf.TransformDir(Gf.Vec3d(0, 1, 0))[1], 0)
        self.assertFalse(camera.GetFStopAttr().HasAuthoredValue())

    def test_thin_lens_camera(self):
        camera = UsdGeom.Camera(self.prim("/Scene/Cameras/Lens"))
        focal = camera.GetFocalLengthAttr().Get()
        self.assertAlmostEqual(camera.GetFocusDistanceAttr().Get(), 7.0, places=5)
        # radius 0.1 scene units = diameter 2 in lens units of a tenth of a unit
        self.assertAlmostEqual(camera.GetFStopAttr().Get(), focal / 2.0, places=3)
        # translate then a half turn about y: the camera moves to (-1, 2, -9) and looks along -z
        xf = UsdGeom.Xformable(camera.GetPrim()).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
        self.assertVecClose(xf.TransformDir(Gf.Vec3d(0, 0, -1)), (0, 0, -1), tol=1e-5)

    def test_render_settings_hold_the_film(self):
        settings = UsdRender.Settings.GetStageRenderSettings(self.stage)
        self.assertTrue(settings)
        self.assertEqual(settings.GetPath(), "/Scene/Render/Settings")
        self.assertEqual(tuple(settings.GetResolutionAttr().Get()), (320, 240))
        self.assertEqual([str(p) for p in settings.GetCameraRel().GetTargets()],
                         ["/Scene/Cameras/Main"])  # the first sensor
        products = [str(p) for p in settings.GetProductsRel().GetTargets()]
        self.assertEqual(products, ["/Scene/Render/Products/Main", "/Scene/Render/Products/Lens"])
        lens = UsdRender.Product(self.stage.GetPrimAtPath(products[1]))
        self.assertEqual(tuple(lens.GetResolutionAttr().Get()), (768, 576))  # Mitsuba's default
        self.assertEqual([str(p) for p in lens.GetCameraRel().GetTargets()],
                         ["/Scene/Cameras/Lens"])
        # a colour variable, so a renderer that writes the products has an image to write
        self.assertEqual([str(p) for p in lens.GetOrderedVarsRel().GetTargets()],
                         ["/Scene/Render/Vars/color"])
        var = UsdRender.Var(self.stage.GetPrimAtPath("/Scene/Render/Vars/color"))
        self.assertEqual(var.GetSourceNameAttr().Get(), "color")
        self.assertEqual(lens.GetProductNameAttr().Get(), "Lens.exr")

    def test_the_area_emitter_is_geometry_with_an_emissive_material(self):
        # no light prims: the rectangle itself emits through its material
        self.assertFalse(self.stage.GetPrimAtPath("/Scene/Lights"))
        light = self.prim("/Scene/Shapes/Light")
        self.assertTrue(light.IsA(UsdGeom.Mesh))
        material = UsdShade.MaterialBindingAPI(light).ComputeBoundMaterial()[0]
        self.assertEqual(material.GetPath(), "/Scene/Materials/Light_Emission")

    def test_dropped_elements_are_recorded(self):
        note = self.stage.GetRootLayer().customLayerData["mitsuba"]
        self.assertEqual(note["version"], "3.0.0")
        dropped = list(note["dropped"])
        self.assertTrue(any("non-uniform scale" in d for d in dropped), dropped)
        # only render settings are listed
        self.assertFalse(any("<bsdf>" in d for d in dropped), dropped)
        self.assertTrue(any("<integrator>" in d for d in dropped), dropped)

    def test_bounding_box_is_sane(self):
        cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_])
        box = cache.ComputeWorldBound(self.stage.GetDefaultPrim()).ComputeAlignedRange()
        self.assertFalse(box.IsEmpty())
        for v in list(box.GetMin()) + list(box.GetMax()):
            self.assertTrue(math.isfinite(v))
            self.assertLess(abs(v), 20)

    def test_usdchecker_passes(self):
        code, out, err = t.run_usdchecker(t.data("shapes.xml"))
        self.assertEqual(code, 0, out + err)

    def test_flattened_stage_matches_the_golden_file(self):
        self.assertGolden(t.data("shapes.xml"), t.data("shapes.usda"))

    def test_the_output_is_deterministic(self):
        first = t.run_tool("usdcat", "--flatten", t.data("shapes.xml"))
        second = t.run_tool("usdcat", "--flatten", t.data("shapes.xml"))
        self.assertEqual(first[0], 0, first[2])
        self.assertEqual(first[1], second[1])


class InstancingFixtureTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("instancing.xml"))

    def test_prototype_and_native_instances(self):
        proto = self.stage.GetPrimAtPath("/Scene/Prototypes/Pair")
        self.assertTrue(proto)
        self.assertEqual(proto.GetSpecifier(), Sdf.SpecifierClass)  # not drawn on its own
        self.assertEqual([p.GetName() for p in proto.GetAllChildren()], ["cube_0", "obj_0"])
        left = self.stage.GetPrimAtPath("/Scene/Shapes/Left")
        right = self.stage.GetPrimAtPath("/Scene/Shapes/instance_0")
        for prim in (left, right):
            self.assertTrue(prim.IsInstance())
            self.assertTrue(prim.IsInstanceable())
        self.assertEqual(len(self.stage.GetPrototypes()), 1)
        self.assertEqual(left.GetPrototype(), right.GetPrototype())
        self.assertVecClose(world_position(left), (-3, 0, 0))

    def test_instance_contents_resolve_through_the_include_folder(self):
        left = self.stage.GetPrimAtPath("/Scene/Shapes/Left")
        proxies = Usd.TraverseInstanceProxies()
        children = [c.GetName() for c in left.GetFilteredChildren(proxies)]
        self.assertEqual(children, ["cube_0", "obj_0"])
        by_name = {c.GetName(): c for c in left.GetFilteredChildren(proxies)}
        tri = UsdGeom.Mesh(by_name["obj_0"])
        self.assertTrue(tri, "the mesh is reachable as an instance proxy")
        self.assertEqual(len(tri.GetPointsAttr().Get()), 3)  # ../meshes/tri.obj from parts/
        # an instance proxy still finds its material
        bound = UsdShade.MaterialBindingAPI(by_name["cube_0"]).ComputeBoundMaterial()[0]
        self.assertEqual(bound.GetPath(), "/Scene/Materials/Default")

    def test_bounds_include_the_instances(self):
        cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_])
        box = cache.ComputeWorldBound(self.stage.GetPrimAtPath("/Scene/Shapes")).ComputeAlignedRange()
        self.assertLess(box.GetMin()[0], -3.4)
        self.assertGreater(box.GetMax()[0], 2.5)  # the right one is turned about the origin after its move

    def test_no_emitter_means_no_light(self):
        self.assertFalse(self.stage.GetPrimAtPath("/Scene/Lights"))

    def test_usdchecker_passes(self):
        code, out, err = t.run_usdchecker(t.data("instancing.xml"))
        self.assertEqual(code, 0, out + err)

    def test_flattened_stage_matches_the_golden_file(self):
        self.assertGolden(t.data("instancing.xml"), t.data("instancing.usda"))


class LegacyFixtureTest(t.StageTestCase):
    def test_version_05_names_are_upgraded(self):
        stage = t.open_stage(t.data("legacy_0_5.xml"))
        cam = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/perspective_0"))
        self.assertTrue(cam)
        # fovAxis = y on a 2:1 film
        aspect = 2.0
        expected = 36.0 / aspect / 2 / math.tan(math.radians(15))
        self.assertAlmostEqual(cam.GetFocalLengthAttr().Get(), expected, places=3)
        xf = UsdGeom.Xformable(cam.GetPrim()).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
        self.assertVecClose(xf.ExtractTranslation(), (0, 1, 6), tol=1e-5)  # lookAt of an old file
        box = stage.GetPrimAtPath("/Scene/Shapes/cube_0")
        self.assertVecClose(world_position(box), (1, 1, 0))
        tri = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/obj_0"))
        self.assertEqual(tri.GetOrientationAttr().Get(), "leftHanded")  # flipNormals
        self.assertEqual(tri.GetNormalsInterpolation(), "uniform")      # faceNormals
        self.assertEqual(stage.GetRootLayer().customLayerData["mitsuba"]["version"], "0.5.0")

    def test_flattened_stage_matches_the_golden_file(self):
        self.assertGolden(t.data("legacy_0_5.xml"), t.data("legacy_0_5.usda"))


class AxisArgumentsTest(t.StageTestCase):
    def test_default_has_no_conversion_transform(self):
        stage = t.open_stage(t.data("minimal.xml"))
        self.assertEqual(UsdGeom.GetStageUpAxis(stage), "Y")
        self.assertEqual(len(UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps()), 0)

    def test_z_up_source_is_converted_on_the_default_prim(self):
        stage = t.open_stage(t.data("shapes.xml"), mitsubaSourceUpAxis="Z")
        self.assertEqual(UsdGeom.GetStageUpAxis(stage), "Y")
        self.assertEqual(len(UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps()), 1)
        # source +z (up) becomes +y: the sphere at source (2, 1, 0) is at (2, 0, -1)
        sphere = stage.GetPrimAtPath("/Scene/Shapes/sphere_0")
        self.assertVecClose(world_position(sphere), (2, 0, -1), tol=1e-5)
        # the shapes below keep their own transforms
        self.assertEqual(len(UsdGeom.Xformable(sphere).GetOrderedXformOps()), 1)

    def test_conversion_can_be_turned_off(self):
        stage = t.open_stage(t.data("shapes.xml"), mitsubaSourceUpAxis="Z",
                             mitsubaSourceMetersPerUnit="0.01", mitsubaConvertAxes="0")
        self.assertEqual(UsdGeom.GetStageUpAxis(stage), "Z")
        self.assertAlmostEqual(UsdGeom.GetStageMetersPerUnit(stage), 0.01)
        self.assertEqual(len(UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps()), 0)
        sphere = stage.GetPrimAtPath("/Scene/Shapes/sphere_0")
        self.assertVecClose(world_position(sphere), (2, 1, 0), tol=1e-5)

    def test_units_scale_on_the_same_transform(self):
        stage = t.open_stage(t.data("shapes.xml"), mitsubaSourceMetersPerUnit="0.01")
        self.assertEqual(UsdGeom.GetStageMetersPerUnit(stage), 1.0)
        sphere = stage.GetPrimAtPath("/Scene/Shapes/sphere_0")
        self.assertVecClose(world_position(sphere), (0.02, 0.01, 0), tol=1e-7)

    def test_bad_values_are_ignored(self):
        stage = t.open_stage(t.data("shapes.xml"), mitsubaSourceUpAxis="W",
                             mitsubaSourceMetersPerUnit="-3", mitsubaConvertAxes="maybe")
        self.assertEqual(len(UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps()), 0)
        self.assertEqual(UsdGeom.GetStageUpAxis(stage), "Y")

    def test_arguments_do_not_widen_what_is_read(self):
        # Arguments never carry paths: an unknown one is ignored and the same files are read.
        a = t.open_stage(t.data("shapes.xml"))
        b = t.open_stage(t.data("shapes.xml"), mitsubaMeshRoot="/", filename="/etc/passwd")
        self.assertEqual([str(p.GetPath()) for p in a.Traverse()],
                         [str(p.GetPath()) for p in b.Traverse()])


class SearchPathTest(t.StageTestCase):
    def test_path_element_adds_a_folder_for_meshes_and_images_of_every_file(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            for sub in ("scenes", "scenes/include", "common"):
                os.makedirs(os.path.join(folder, sub))
            with open(os.path.join(folder, "common", "tri.obj"), "w") as f:
                f.write("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")
            with open(os.path.join(folder, "common", "sky.exr"), "wb") as f:
                f.write(b"x")
            with open(os.path.join(folder, "scenes", "include", "sky.xml"), "w") as f:
                f.write('<scene version="3.0.0"><emitter type="envmap" id="Env">'
                        '<string name="filename" value="sky.exr"/></emitter></scene>')
            with open(os.path.join(folder, "scenes", "main.xml"), "w") as f:
                f.write('<scene version="3.0.0"><path value="../common"/>'
                        '<include filename="include/sky.xml"/>'
                        '<shape type="obj" id="Tri"><string name="filename" value="tri.obj"/></shape>'
                        '<sensor type="perspective"><transform name="to_world">'
                        '<lookat origin="0,0,5" target="0,0,0" up="0,1,0"/></transform></sensor>'
                        '</scene>')
            stage = t.open_stage(os.path.join(folder, "scenes", "main.xml"))
            tri = stage.GetPrimAtPath("/Scene/Shapes/Tri")
            self.assertTrue(tri and tri.IsA(UsdGeom.Mesh))
            self.assertEqual(len(UsdGeom.Mesh(tri).GetFaceVertexCountsAttr().Get()), 1)
            env = UsdLux.DomeLight(stage.GetPrimAtPath("/Scene/Lights/Env"))
            self.assertEqual(env.GetTextureFileAttr().Get().path, "../common/sky.exr")


class SharedAreaEmitterTest(t.StageTestCase):
    def test_an_area_emitter_defined_at_the_top_and_referenced_by_a_shape_lights_it(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "s.xml")
            with open(path, "w") as f:
                # the emitter comes after the shape that refers to it
                f.write('<scene version="3.0.0">'
                        '<shape type="sphere" id="Lamp"><ref id="E"/></shape>'
                        '<emitter type="area" id="E"><rgb name="radiance" value="1, 2, 3"/></emitter>'
                        '<sensor type="perspective"><transform name="to_world">'
                        '<lookat origin="0,0,5" target="0,0,0" up="0,1,0"/></transform></sensor>'
                        '</scene>')
            ok, err = t.open_in_subprocess(path)
            self.assertTrue(ok, err)
            self.assertNotIn("area emitter outside a shape", err)
            stage = t.open_stage(path)
            lamp = stage.GetPrimAtPath("/Scene/Shapes/Lamp")
            material = UsdShade.MaterialBindingAPI(lamp).ComputeBoundMaterial()[0]
            self.assertTrue(material and material.GetPath().name.endswith("_Emission"))


class ErrorsTest(t.StageTestCase):
    def test_missing_include_is_a_clear_error(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "s.xml")
            with open(path, "w") as f:
                f.write('<scene version="3.0.0"><include filename="nope.xml"/></scene>')
            ok, err = t.open_in_subprocess(path)
            self.assertFalse(ok)
            self.assertIn("<include> cannot be read", err)

    def test_include_cycle_is_a_clear_error(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            for a, b in (("a.xml", "b.xml"), ("b.xml", "a.xml")):
                with open(os.path.join(folder, a), "w") as f:
                    f.write('<scene version="3.0.0"><include filename="%s"/></scene>' % b)
            ok, err = t.open_in_subprocess(os.path.join(folder, "a.xml"))
            self.assertFalse(ok)
            self.assertIn("cycle", err)


if __name__ == "__main__":
    t.run()
