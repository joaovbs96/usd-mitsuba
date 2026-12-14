# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The downloaded Mitsuba scenes (see the README; skipped when they are not
there) open with their geometry, cameras and lights: shape counts and kinds,
camera numbers, film size, bounds, emitters, usdchecker, and the same result
from the 0.5 and 3.0 files of one scene."""

import math
import os
import unittest

from pxr import Gf, Usd, UsdGeom, UsdLux, UsdRender, UsdShade

import scene_sources
import usd_scene_import_test as t

scene_files = scene_sources.resource_scene_files
scene_path = scene_sources.resource_scene_path
name_of = scene_sources.name_of


def emissive_shapes(stage):
    """Names of the shapes whose bound material emits."""
    names = []
    for prim in stage.GetPrimAtPath("/Scene/Shapes").GetChildren():
        material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
        if material and material.GetPath().name.endswith("_Emission"):
            names.append(prim.GetName())
    return names


def emission_of(stage, name):
    prim = stage.GetPrimAtPath("/Scene/Shapes/" + name)
    material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
    surface = material.GetSurfaceOutput("mtlx").GetConnectedSources()[0][0].source
    lum = surface.GetInput("emission_luminance").Get()
    return tuple(lum * c for c in surface.GetInput("emission_color").Get())


def light_prims(stage):
    return [p for p in stage.Traverse() if p.HasAPI(UsdLux.LightAPI)]


def summary(stage):
    cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_])
    box = cache.ComputeWorldBound(stage.GetDefaultPrim()).ComputeAlignedRange()
    kinds = {}
    for prim in stage.GetPrimAtPath("/Scene/Shapes").GetChildren():
        kinds[prim.GetTypeName()] = kinds.get(prim.GetTypeName(), 0) + 1
    return box, kinds


NO_SCENES = ("no downloaded Mitsuba scenes: set USD_SCENE_IMPORT_TEST_SCENES to the folder that "
             "holds <scene>/mitsuba/<scene>/scene*.xml, or PRISM_TEST_DATA_CACHE to the cache of the "
             "prism-rt-test-data tool, which downloads them")


@unittest.skipUnless(scene_files(), NO_SCENES)
class RealScenesTest(t.StageTestCase):
    def test_every_scene_opens_with_geometry_and_a_camera(self):
        for path in scene_files():
            with self.subTest(scene=name_of(path)):
                stage = t.open_stage(path)
                self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
                shapes = stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
                self.assertGreaterEqual(len(shapes), 3)
                cameras = stage.GetPrimAtPath("/Scene/Cameras").GetChildren()
                self.assertEqual(len(cameras), 1)
                box, _ = summary(stage)
                self.assertFalse(box.IsEmpty())
                for v in list(box.GetMin()) + list(box.GetMax()):
                    self.assertTrue(math.isfinite(v))
                    self.assertLess(abs(v), 100)
                settings = UsdRender.Settings.GetStageRenderSettings(stage)
                self.assertEqual([str(p) for p in settings.GetCameraRel().GetTargets()],
                                 [str(cameras[0].GetPath())])
                # no scene has a placeholder dome; lights are the file's own emitters
                self.assertFalse(stage.GetPrimAtPath("/Scene/Lights/EnvironmentPlaceholder"))
                lights = [p for p in stage.Traverse() if p.HasAPI(UsdLux.LightAPI)]
                emissive = emissive_shapes(stage)
                self.assertGreater(len(lights) + len(emissive), 0)

    def test_every_scene_passes_usdchecker(self):
        for path in scene_files():
            with self.subTest(scene=name_of(path)):
                code, out, err = t.run_usdchecker(path)
                self.assertEqual(code, 0, out + err)

    def test_cornell_box(self):
        for name in ("scene_v3.xml", "scene_v0.6.xml"):
            with self.subTest(file=name):
                stage = t.open_stage(scene_path("cornell-box", name))
                box, kinds = summary(stage)
                self.assertEqual(kinds, {"Mesh": 6, "Cube": 2})  # 5 walls and the light, 2 boxes
                # the room is [-1, 1] x [0, 2] x [-1, 1]
                self.assertVecClose(box.GetMin(), (-1, 0, -1), tol=1e-4)
                self.assertVecClose(box.GetMax(), (1, 2, 1), tol=1e-4)
                cam = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/perspective_0"))
                # fov 19.5 degrees across the 1024 x 1024 film
                self.assertAlmostEqual(cam.GetFocalLengthAttr().Get(),
                                       18 / math.tan(math.radians(19.5 / 2)), places=3)
                xf = UsdGeom.Xformable(cam.GetPrim()).ComputeLocalToWorldTransform(
                    Usd.TimeCode.Default())
                self.assertVecClose(xf.ExtractTranslation(), (0, 1, 6.8), tol=1e-5)
                self.assertVecClose(xf.TransformDir(Gf.Vec3d(0, 0, -1)), (0, 0, -1), tol=1e-5)
                settings = UsdRender.Settings.GetStageRenderSettings(stage)
                self.assertEqual(tuple(settings.GetResolutionAttr().Get()), (1024, 1024))
                # the light is the rectangle: geometry with an emission of (17, 12, 4)
                self.assertEqual(light_prims(stage), [])
                # the 0.5 file has no ids, so the shapes are named by type and order
                light = "Light" if name == "scene_v3.xml" else "rectangle_5"
                self.assertEqual(emissive_shapes(stage), [light])
                self.assertVecClose(emission_of(stage, light), (17, 12, 4), tol=1e-3)
                self.assertEqual(stage.GetPrimAtPath("/Scene/Shapes/" + light).GetTypeName(), "Mesh")
                # it faces down: the quad's +Z (the emitting side) goes to world -Y
                xf = UsdGeom.Xformable(stage.GetPrimAtPath("/Scene/Shapes/" + light))
                m = xf.ComputeLocalToWorldTransform(Usd.TimeCode.Default())
                self.assertVecClose(m.TransformDir(Gf.Vec3d(0, 0, 1)).GetNormalized(), (0, -1, 0),
                                    tol=1e-5)
                self.assertVecClose(m.Transform(Gf.Vec3d(0, 0, 0)), (-0.005, 1.98, -0.03), tol=1e-5)

    def test_matpreview_has_its_serialized_meshes(self):
        # three meshes of one .serialized file: the plane, the inner and the outer shell
        path = scene_path("matpreview", "scene_v3.xml")
        if not os.path.exists(path):
            self.skipTest("matpreview is not in the scenes folder")
        stage = t.open_stage(path)
        shapes = stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
        meshes = [s for s in shapes if s.IsA(UsdGeom.Mesh)]
        self.assertEqual(len(meshes), 3)
        counts = sorted(len(UsdGeom.Mesh(m).GetFaceVertexCountsAttr().Get()) for m in meshes)
        self.assertEqual(counts, [512, 3936, 57152])
        box, _ = summary(stage)
        self.assertFalse(box.IsEmpty())

    def test_veach_mis(self):
        for name in ("scene_v3.xml", "scene_v0.6.xml"):
            with self.subTest(file=name):
                stage = t.open_stage(scene_path("veach-mis", name))
                box, kinds = summary(stage)
                self.assertEqual(kinds, {"Cube": 4, "Mesh": 2, "Sphere": 3})
                cam = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/perspective_0"))
                aspect = 1280 / 720
                self.assertAlmostEqual(cam.GetFocalLengthAttr().Get(),
                                       18 / math.tan(math.radians(35 / 2)), places=3)
                self.assertAlmostEqual(cam.GetVerticalApertureAttr().Get(), 36 / aspect, places=4)
                settings = UsdRender.Settings.GetStageRenderSettings(stage)
                self.assertEqual(tuple(settings.GetResolutionAttr().Get()), (1280, 720))
                # three emissive spheres of different sizes and radiances
                self.assertEqual(light_prims(stage), [])
                names = (["Null_0001", "Null_0002", "Null_0003"] if name == "scene_v3.xml"
                         else ["sphere_0", "sphere_1", "sphere_2"])
                self.assertEqual(emissive_shapes(stage), names)
                for shape, radiance in zip(names, (7.59909, 30.3964, 3039.64)):
                    self.assertVecClose(emission_of(stage, shape), (radiance,) * 3,
                                        tol=1e-4 * radiance)
                    self.assertEqual(stage.GetPrimAtPath("/Scene/Shapes/" + shape).GetTypeName(),
                                     "Sphere")

    def test_the_05_and_30_files_give_the_same_geometry_and_camera(self):
        for scene in ("cornell-box", "veach-mis"):
            with self.subTest(scene=scene):
                a = t.open_stage(scene_path(scene, "scene_v3.xml"))
                b = t.open_stage(scene_path(scene, "scene_v0.6.xml"))
                box_a, kinds_a = summary(a)
                box_b, kinds_b = summary(b)
                self.assertEqual(kinds_a, kinds_b)
                self.assertVecClose(box_a.GetMin(), box_b.GetMin(), tol=1e-4)
                self.assertVecClose(box_a.GetMax(), box_b.GetMax(), tol=1e-4)
                ca = a.GetPrimAtPath("/Scene/Cameras/perspective_0")
                cb = b.GetPrimAtPath("/Scene/Cameras/perspective_0")
                self.assertEqual(ca.GetAttribute("focalLength").Get(),
                                 cb.GetAttribute("focalLength").Get())
                self.assertEqual(ca.GetAttribute("xformOp:transform").Get(),
                                 cb.GetAttribute("xformOp:transform").Get())

    def test_material_testball_only_has_a_05_file(self):
        stage = t.open_stage(scene_path("material-testball", "scene_v0.6.xml"))
        box, kinds = summary(stage)
        self.assertEqual(kinds, {"Mesh": 4})  # the floor and three OBJ meshes
        names = [p.GetName() for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]
        self.assertEqual(names, ["rectangle_0", "obj_0", "obj_1", "obj_2"])
        for name in ("obj_0", "obj_1", "obj_2"):
            mesh = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/" + name))
            self.assertGreater(len(mesh.GetPointsAttr().Get()), 1000)
            # the OBJ files have no normals: smooth ones were computed
            self.assertEqual(len(mesh.GetNormalsAttr().Get()),
                             len(mesh.GetFaceVertexIndicesAttr().Get()))
        # the ball stands on the floor
        self.assertLess(box.GetMax()[1], 2.0)
        self.assertGreater(box.GetMax()[1], 0.5)
        cam = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/perspective_0"))
        self.assertAlmostEqual(cam.GetFocalLengthAttr().Get(),
                               18 / math.tan(math.radians(17.5)), places=3)
        note = stage.GetRootLayer().customLayerData["mitsuba"]
        self.assertEqual(note["version"], "0.5.0")
        dropped = " ".join(note["dropped"])
        self.assertNotIn("<texture>", dropped)  # the floor's checkerboard is imported
        self.assertNotIn("<bsdf>", dropped)
        # the environment map is the one light: a lat-long dome over the original file
        self.assertNotIn("<emitter>", dropped)
        lights = light_prims(stage)
        self.assertEqual([str(p.GetPath()) for p in lights], ["/Scene/Lights/envmap_0"])
        dome = UsdLux.DomeLight(lights[0])
        self.assertEqual(dome.GetTextureFileAttr().Get().path, "textures/envmap.hdr")
        self.assertEqual(dome.GetTextureFormatAttr().Get(), "latlong")
        self.assertEqual(dome.GetIntensityAttr().Get(), 1.0)
        self.assertEqual(emissive_shapes(stage), [])
        # the file's to_world is a yaw; the dome keeps its rotation and drops the translation
        xf = UsdGeom.Xformable(lights[0]).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
        self.assertVecClose(xf.Transform(Gf.Vec3d(0, 0, 0)), (0, 0, 0))
        self.assertVecClose(xf.TransformDir(Gf.Vec3d(0, 0, 1)), (0.386527, 0, -0.922278), tol=1e-5)


def surface_at(stage, shape):
    prim = stage.GetPrimAtPath("/Scene/Shapes/" + shape)
    material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
    return material, UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())


def source_of(shader, name):
    sources = shader.GetInput(name).GetConnectedSources()[0]
    return UsdShade.Shader(sources[0].source.GetPrim()) if sources else None


@unittest.skipUnless(scene_files(), NO_SCENES)
class RealSceneMaterialsTest(t.StageTestCase):
    def test_cornell_walls_boxes_and_light(self):
        stage = t.open_stage(scene_path("cornell-box", "scene_v3.xml"))
        want = {"LeftWallBSDF": (0.63, 0.065, 0.05), "RightWallBSDF": (0.14, 0.45, 0.091),
                "FloorBSDF": (0.725, 0.71, 0.68), "TallBoxBSDF": (0.725, 0.71, 0.68)}
        for name, color in want.items():
            material = UsdShade.Material(stage.GetPrimAtPath("/Scene/Materials/" + name))
            self.assertTrue(material, name)
            s = UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())
            self.assertVecClose(s.GetInput("base_color").Get(), color, tol=1e-6)
            self.assertEqual(s.GetInput("specular_weight").Get(), 0)
        # every shape is bound to the material of its id, and walls are double sided
        for prim in stage.GetPrimAtPath("/Scene/Shapes").GetChildren():
            bound = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
            self.assertTrue(bound, prim.GetPath())
            self.assertTrue(prim.GetAttribute("doubleSided").Get(), prim.GetPath())
        # the light keeps its black diffuse bsdf and emits
        material, s = surface_at(stage, "Light")
        self.assertEqual(material.GetPath().name, "Light_Emission")
        self.assertVecClose(s.GetInput("base_color").Get(), (0, 0, 0))
        self.assertGreater(s.GetInput("emission_luminance").Get(), 1)

    def test_veach_plates_are_rough_conductors_in_four_roughnesses(self):
        stage = t.open_stage(scene_path("veach-mis", "scene_v3.xml"))
        roughness = {}
        for name, alpha in (("SmoothBSDF", 0.01), ("GlossyBSDF", 0.05), ("RoughBSDF", 0.1),
                            ("SuperRoughBSDF", 0.25)):
            material = UsdShade.Material(stage.GetPrimAtPath("/Scene/Materials/" + name))
            self.assertTrue(material, name)
            s = UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())
            self.assertEqual(s.GetInput("base_metalness").Get(), 1)
            # Beckmann alphas become GGX alphas of the same highlight core
            self.assertAlmostEqual(s.GetInput("specular_roughness").Get(),
                                   math.sqrt(alpha / 1.1), places=6)
            # specular_reflectance 0.3 scales the whole curve: weight 0.3, copper's own F0
            # (red is high, blue lower)
            self.assertAlmostEqual(s.GetInput("specular_weight").Get(), 0.3, places=6)
            base = s.GetInput("base_color").Get()
            self.assertTrue(0.9 < base[0] and base[2] < base[1] < base[0], base)
            roughness[name] = s.GetInput("specular_roughness").Get()
        self.assertEqual(sorted(roughness.values()), [roughness[n] for n in (
            "SmoothBSDF", "GlossyBSDF", "RoughBSDF", "SuperRoughBSDF")])
        # the light spheres have a black diffuse bsdf and emit
        emitting = [p for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
                    if UsdShade.MaterialBindingAPI(p).ComputeBoundMaterial()[0].GetPath().name.endswith("_Emission")]
        self.assertEqual(len(emitting), 3)

    def test_testball_checker_floor_and_coated_metal(self):
        stage = t.open_stage(scene_path("material-testball", "scene_v0.6.xml"))
        _, floor = surface_at(stage, "rectangle_0")
        mix = source_of(floor, "base_color")
        self.assertEqual(mix.GetIdAttr().Get(), "ND_mix_color3")
        self.assertVecClose(mix.GetInput("bg").Get(), (0.725, 0.71, 0.68), tol=1e-6)  # color0
        self.assertVecClose(mix.GetInput("fg").Get(), (0.325, 0.31, 0.25), tol=1e-6)  # color1
        # the ball: a coating over a rough copper conductor
        _, ball = surface_at(stage, "obj_0")
        self.assertEqual(ball.GetInput("base_metalness").Get(), 1)
        self.assertAlmostEqual(ball.GetInput("coat_ior").Get(), 1.7, places=5)
        for got, sigma in zip(ball.GetInput("coat_color").Get(), (0.1, 0.2, 0.5)):
            self.assertAlmostEqual(got, math.exp(-2 * sigma * 5), places=5)
        self.assertAlmostEqual(ball.GetInput("specular_roughness").Get(),
                               math.sqrt(0.1 / 1.1), places=6)
        # both ball meshes share one material, the stand has its own
        m0, _ = surface_at(stage, "obj_0")
        m1, _ = surface_at(stage, "obj_1")
        m2, stand = surface_at(stage, "obj_2")
        self.assertEqual(m0.GetPath(), m1.GetPath())
        self.assertNotEqual(m0.GetPath(), m2.GetPath())
        self.assertVecClose(stand.GetInput("base_color").Get(), (0.2, 0.2, 0.2), tol=1e-6)

    @unittest.skipUnless(os.path.exists(scene_path("glass-of-water", "scene_v3.xml")),
                         "glass-of-water is not downloaded")
    def test_glass_of_water_dielectrics_and_conductor_backdrop(self):
        stage = t.open_stage(scene_path("glass-of-water", "scene_v3.xml"))

        def surface(name):
            material = UsdShade.Material(stage.GetPrimAtPath("/Scene/Materials/" + name))
            self.assertTrue(material, name)
            return UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())

        # the bubbles' relative 0.763 (air in ice) becomes the air's own index 1
        for name, ior in (("WaterAirBSDF", 1.33), ("GlassBSDF", 1.5), ("IceAirBSDF", 1.31),
                          ("AirIceBSDF", 1)):
            s = surface(name)
            self.assertEqual(s.GetInput("transmission_weight").Get(), 1)
            self.assertAlmostEqual(s.GetInput("specular_ior").Get(), ior, places=5)
            self.assertEqual(s.GetInput("specular_roughness").Get(), 0)
        # the floor and the backdrop: GGX conductors scaled by 0.578596 at every angle
        for name in ("FloorBSDF", "BackdropBSDF"):
            s = surface(name)
            self.assertAlmostEqual(s.GetInput("specular_weight").Get(), 0.578596, places=5)
            self.assertAlmostEqual(s.GetInput("specular_roughness").Get(), math.sqrt(0.1), places=6)
        # the inner interfaces are bound to the shapes of their ids
        prim = stage.GetPrimAtPath("/Scene/Shapes/AirIce_0001")
        self.assertEqual(UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0].GetPath(),
                         "/Scene/Materials/AirIceBSDF")

    @unittest.skipUnless(os.path.exists(scene_path("teapot", "scene_v3.xml")),
                         "teapot is not downloaded")
    def test_teapot_nonlinear_plastic_and_checker_floor(self):
        stage = t.open_stage(scene_path("teapot", "scene_v3.xml"))
        _, teapot = surface_at(stage, "Material_0001")
        self.assertAlmostEqual(teapot.GetInput("specular_ior").Get(), 1.5, places=5)
        self.assertEqual(teapot.GetInput("specular_roughness").Get(), 0)
        base = teapot.GetInput("base_color").Get()
        # nonlinear R = 0.9 at eta 1.5: 0.9 / (1 - 0.9 * 0.596811) * 0.908222^2 / 2.25 / (1 - 0.08622)
        self.assertAlmostEqual(base[0], 0.78009, places=4)
        _, floor = surface_at(stage, "Floor")
        mix = source_of(floor, "base_color")
        self.assertVecClose(mix.GetInput("bg").Get(), (0.325, 0.31, 0.25), tol=1e-6)  # color0
        self.assertVecClose(mix.GetInput("fg").Get(), (0.725, 0.71, 0.68), tol=1e-6)  # color1

    def test_every_scene_passes_usdchecker_with_its_materials(self):
        for path in scene_files():
            with self.subTest(scene=name_of(path)):
                code, out, err = t.run_usdchecker(path)
                self.assertEqual(code, 0, out + err)


if __name__ == "__main__":
    t.run()
