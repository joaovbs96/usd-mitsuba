// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Emitters: scene text to shape emission and light descriptions.

#include <cmath>
#include <filesystem>
#include <string>

#include "mitsuba/emitters.h"
#include "mitsuba/parser.h"
#include "test_helpers.h"
#include "usd_scene_import/io/radiometry.h"

using namespace usd_mitsuba;
using namespace helpers;
using usd_scene_import::kPi;
using usd_scene_import::TransformDirection;

namespace {

bool Read(const std::string& body, SceneDescription* scene, Problems* problems,
          ParseOptions options = ParseOptions()) {
  const std::string sensor =
      body.find("<sensor") == std::string::npos ? "<sensor type=\"perspective\"/>" : "";
  problems->clear();
  return ParseMitsubaScene("<scene version=\"3.0.0\">" + body + sensor + "</scene>", options,
                           scene, problems);
}

bool Read05(const std::string& body, SceneDescription* scene, Problems* problems) {
  problems->clear();
  return ParseMitsubaScene("<scene version=\"0.5.0\">" + body + "<sensor type=\"perspective\"/></scene>",
                           ParseOptions(), scene, problems);
}

std::string Area(const std::string& radiance) {
  return "<emitter type=\"area\">" + radiance + "</emitter>";
}

std::string Rgb(const std::string& v) { return "<rgb name=\"radiance\" value=\"" + v + "\"/>"; }

// The light's USD direction: where a USD light with this frame shines.
Vec3 Shines(const LightDesc& l) { return TransformDirection(l.local, {0, 0, -1}); }

// Mitsuba's envmap lookup (docs and src/emitters/envmap.cpp): the image
// coordinates of a world direction.
void MitsubaEnvmapUv(const Vec3& d, const Mat4& to_world, double* u, double* v) {
  Mat4 inv;
  usd_scene_import::Mat4Invert(to_world, &inv);
  const Vec3 l = TransformDirection(inv, d);
  const double len = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
  double uu = std::atan2(l[0], -l[2]) / (2 * kPi);
  uu -= std::floor(uu);
  *u = uu;
  *v = std::acos(std::fmax(-1.0, std::fmin(1.0, l[1] / len))) / kPi;
}

// UsdLuxDomeLight's lat-long convention for a dome with frame `local`: the
// image centre is local +Z, a quarter turn is +X, the top row is +Y.
void UsdDomeUv(const Vec3& d, const Mat4& local, double* u, double* v) {
  MitsubaEnvmapUv(d, local, u, v);  // the same formula on the dome's own frame
}

void CheckUvNear(const Vec3& d, const Mat4& to_world, const Mat4& dome) {
  double u1, v1, u2, v2;
  MitsubaEnvmapUv(d, to_world, &u1, &v1);
  UsdDomeUv(d, dome, &u2, &v2);
  const double du = std::fabs(u1 - u2);
  CHECK_NEAR(std::fmin(du, 1 - du), 0.0, 1e-6);
  CHECK_NEAR(v1, v2, 1e-6);
}

}  // namespace

// ---- area emitters

TEST(RectangleAreaEmitterKeepsItsPlacementFacingAndRadiance) {
  // to_world = translate(1, 2, 3) * rotate(x, 90) * scale(2, 0.5, 1): local +z goes
  // to world -y.
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"rectangle\"><transform name=\"to_world\"><scale x=\"2\" y=\"0.5\" "
             "z=\"1\"/><rotate x=\"1\" angle=\"90\"/><translate x=\"1\" y=\"2\" z=\"3\"/>"
             "</transform>" +
                 Area(Rgb("10, 20, 30")) + "</shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 1u);
  if (scene.shapes.empty()) return;
  const ShapeDesc& s = scene.shapes[0];
  CHECK(s.emissive);
  CHECK_VEC(s.emission, (Vec3{10, 20, 30}));
  CHECK_VEC(Apply(s.local, {0, 0, 0}), (Vec3{1, 2, 3}));
  const Vec3 n = TransformDirection(s.local, {0, 0, 1});
  CHECK_VEC(n, (Vec3{0, -1, 0}));
  // The quad is [-1, 1]^2: 4 by 1 in the world.
  const Vec3 ex = TransformDirection(s.local, {2, 0, 0});
  const Vec3 ey = TransformDirection(s.local, {0, 2, 0});
  CHECK_NEAR(std::sqrt(ex[0] * ex[0] + ex[1] * ex[1] + ex[2] * ex[2]), 4.0, 1e-9);
  CHECK_NEAR(std::sqrt(ey[0] * ey[0] + ey[1] * ey[1] + ey[2] * ey[2]), 1.0, 1e-9);
  CHECK(!s.flip_normals);
}

TEST(FlipNormalsTurnsTheEmittingSideAround) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"rectangle\"><boolean name=\"flip_normals\" value=\"true\"/>" +
                 Area(Rgb("1")) + "</shape>",
             &scene, &problems));
  CHECK(scene.shapes.at(0).emissive);
  CHECK(scene.shapes.at(0).flip_normals);
  CHECK(scene.shapes.at(0).mesh.normals.at(0)[2] < 0);  // negated +z
}

TEST(AreaEmittersOnEveryShapeKindStayGeometry) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"sphere\"><float name=\"radius\" value=\"2\"/>" + Area(Rgb("3")) +
                 "</shape><shape type=\"cube\">" + Area(Rgb("4")) +
                 "</shape><shape type=\"disk\">" + Area(Rgb("5")) +
                 "</shape><shape type=\"cylinder\">" + Area(Rgb("6")) + "</shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 4u);
  if (scene.shapes.size() != 4u) return;
  CHECK(scene.shapes[0].kind == ShapeDesc::Kind::kSphere);
  CHECK(scene.shapes[1].kind == ShapeDesc::Kind::kCube);
  for (size_t i = 0; i < 4; ++i) {
    CHECK(scene.shapes[i].emissive);
    CHECK_NEAR(scene.shapes[i].emission[0], 3.0 + static_cast<double>(i), 1e-12);
  }
  CHECK(scene.lights.empty());  // no UsdLux light stands in for them
}

TEST(AreaEmitterRadianceKinds) {
  SceneDescription scene;
  Problems problems;
  // A number, an srgb value and a uniform spectrum.
  CHECK(Read("<shape type=\"cube\"><emitter type=\"area\"><float name=\"radiance\" value=\"2.5\"/>"
             "</emitter></shape><shape type=\"cube\"><emitter type=\"area\"><srgb name=\"radiance\" "
             "value=\"0.5, 1, 0\"/></emitter></shape><shape type=\"cube\"><emitter type=\"area\">"
             "<spectrum name=\"radiance\" value=\"4\"/></emitter></shape>",
             &scene, &problems));
  CHECK_VEC(scene.shapes.at(0).emission, (Vec3{2.5, 2.5, 2.5}));
  CHECK_NEAR(scene.shapes.at(1).emission[0], 0.21404, 1e-4);  // decoded from sRGB
  CHECK_NEAR(scene.shapes.at(1).emission[1], 1.0, 1e-9);
  // Mitsuba's RGB variants: a uniform emission spectrum is equal-energy white of
  // that luminance (measured in scalar_rgb: 4 (1.20479, 0.948291, 0.908916)).
  CHECK_NEAR(scene.shapes.at(2).emission[0], 4 * 1.20479, 4e-4);
  CHECK_NEAR(scene.shapes.at(2).emission[1], 4 * 0.948291, 4e-4);
  CHECK_NEAR(scene.shapes.at(2).emission[2], 4 * 0.908916, 4e-4);
  CHECK_NEAR(usd_scene_import::Luminance(scene.shapes.at(2).emission), 4, 4e-3);
  CHECK_EQ(CountWarnings(problems), 0);
}

TEST(AreaEmitterWithATexturedRadianceEmitsTheTexture) {
  SceneDescription scene;
  Problems problems;
  // A nested checkerboard, and one referenced by id.
  const std::string checker =
      "<texture type=\"checkerboard\" name=\"radiance\" id=\"%\"><rgb name=\"color0\" "
      "value=\"0.1\"/><rgb name=\"color1\" value=\"2\"/></texture>";
  std::string nested = checker, top = checker;
  nested.replace(nested.find(" id=\"%\""), 7, "");
  top.replace(top.find("%"), 1, "board");
  CHECK(Read("<shape type=\"rectangle\"><emitter type=\"area\">" + nested +
                 "</emitter></shape>" + top +
                 "<shape type=\"cube\"><emitter type=\"area\"><ref name=\"radiance\" "
                 "id=\"board\"/></emitter></shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 2u);
  if (scene.shapes.size() != 2u) return;
  for (const ShapeDesc& s : scene.shapes) {
    CHECK(s.emissive);
    CHECK(s.emission_texture != nullptr);
    if (s.emission_texture)
      CHECK(s.emission_texture->kind == usd_scene_import::TextureNode::Kind::kChecker);
  }
  // The checker reads texture coordinates, which a USD cube does not have: the
  // cube becomes Mitsuba's cube mesh.
  CHECK(scene.shapes[1].kind == ShapeDesc::Kind::kMesh);
  CHECK(!MessageContains(problems, "dropped"));
}

TEST(AreaEmitterWithoutRadianceUsesOneAndSaysSo) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"cube\"><emitter type=\"area\"/></shape>", &scene, &problems));
  CHECK(scene.shapes.at(0).emissive);
  CHECK_VEC(scene.shapes.at(0).emission, (Vec3{1, 1, 1}));  // Mitsuba's default
  CHECK(MessageContains(problems, "no radiance and 1 is used"));
}

TEST(AreaEmitterThatCannotBeUsedIsDroppedWithAWarning) {
  SceneDescription scene;
  Problems problems;
  // A radiance texture that cannot be read (a bitmap without a file).
  CHECK(Read("<shape type=\"cube\"><emitter type=\"area\"><texture type=\"bitmap\" "
             "name=\"radiance\"/></emitter></shape>",
             &scene, &problems));
  CHECK(!scene.shapes.at(0).emissive);
  CHECK(MessageContains(problems, "radiance texture cannot be read"));
  CHECK(Read("<shape type=\"cube\"><emitter type=\"area\"><rgb name=\"radiance\" value=\"-1, 1, "
             "1\"/></emitter></shape>",
             &scene, &problems));
  CHECK(!scene.shapes.at(0).emissive);
  CHECK(MessageContains(problems, "negative"));
  // Black radiance emits nothing and needs no warning.
  CHECK(Read("<shape type=\"cube\">" + Area(Rgb("0")) + "</shape>", &scene, &problems));
  CHECK(!scene.shapes.at(0).emissive);
  // Another emitter type on a shape.
  CHECK(Read("<shape type=\"cube\"><emitter type=\"point\"/></shape>", &scene, &problems));
  CHECK(!scene.shapes.at(0).emissive);
  CHECK(scene.lights.empty());
  CHECK(MessageContains(problems, "other than"));
}

TEST(AreaEmittersInGroupsAndOnInstancesAreDropped) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"shapegroup\" id=\"g\"><shape type=\"cube\">" + Area(Rgb("1")) +
                 "</shape></shape><shape type=\"instance\">" + Area(Rgb("1")) +
                 "<ref id=\"g\"/></shape>",
             &scene, &problems));
  CHECK(!scene.groups.at(0).shapes.at(0).emissive);
  CHECK(MessageContains(problems, "does not instance emitters"));
}

// ---- constant and envmap

TEST(ConstantEmitterIsAUniformDome) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"constant\" id=\"sky\"><rgb name=\"radiance\" value=\"0.3, 0.3, "
             "0.3\"/></emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 1u);
  const LightDesc& l = scene.lights.at(0);
  CHECK(l.kind == LightDesc::Kind::kDome);
  CHECK_EQ(l.id, std::string("sky"));
  CHECK_VEC(l.radiance, (Vec3{0.3, 0.3, 0.3}));
  CHECK(l.texture.empty());
  CHECK_EQ(CountWarnings(problems), 0);
}

TEST(ConstantEmitterWithoutRadianceUsesOneAndSaysSo) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"constant\"/>", &scene, &problems));
  CHECK_VEC(scene.lights.at(0).radiance, (Vec3{1, 1, 1}));
  CHECK(MessageContains(problems, "has no radiance and 1 is used"));
}

TEST(EnvmapIsADomeThatReferencesTheOriginalImage) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"envmap\"><string name=\"filename\" value=\"textures/sky.exr\"/>"
             "<float name=\"scale\" value=\"2.5\"/><transform name=\"to_world\"><rotate y=\"1\" "
             "angle=\"90\"/><translate y=\"4\"/></transform></emitter>",
             &scene, &problems));
  const LightDesc& l = scene.lights.at(0);
  CHECK(l.kind == LightDesc::Kind::kDome);
  CHECK_EQ(l.texture, std::string("textures/sky.exr"));
  CHECK_NEAR(l.radiance[0], 2.5, 1e-12);
  // Rotation only; the translation is dropped (rotate 90 about y).
  CHECK_VEC(Apply(l.local, {0, 0, 0}), (Vec3{0, 0, 0}));
  CHECK_VEC(TransformDirection(l.local, {0, 0, 1}), (Vec3{1, 0, 0}));
  CHECK_VEC(TransformDirection(l.local, {1, 0, 0}), (Vec3{0, 0, -1}));
  CHECK_EQ(CountWarnings(problems), 0);
}

TEST(AnEnvmapExrWithOtherChromaticitiesCarriesItsColourSpace) {
  const std::filesystem::path dir = FreshFolder("usd_mitsuba_envmap_exr");
  const float rec709[8] = {0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f};
  const float p3[8] = {0.68f, 0.32f, 0.265f, 0.69f, 0.15f, 0.06f, 0.3127f, 0.3290f};
  const float odd[8] = {0.6f, 0.4f, 0.2f, 0.7f, 0.1f, 0.1f, 0.3f, 0.3f};
  WriteExrHeader(dir / "rec709.exr", rec709);
  WriteExrHeader(dir / "p3.exr", p3);
  WriteExrHeader(dir / "odd.exr", odd);
  MemoryFiles files;
  const ParseOptions options = files.Options((dir / "scene.xml").generic_string());
  auto light = [&](const char* name, Problems* problems) {
    SceneDescription scene;
    CHECK(Read(std::string("<emitter type=\"envmap\"><string name=\"filename\" value=\"") + name +
                   "\"/></emitter>",
               &scene, problems, options));
    return scene.lights.at(0);
  };
  Problems problems;
  CHECK(light("rec709.exr", &problems).texture_color_space.empty());
  CHECK_EQ(CountWarnings(problems), 0);
  // Mitsuba converts to Rec. 709 on load; the image keeps its file and gets the tag.
  CHECK_EQ(light("p3.exr", &problems).texture_color_space, std::string("lin_p3d65"));
  CHECK(MessageContains(problems, "white point adaptation"));
  CHECK(light("odd.exr", &problems).texture_color_space.empty());
  CHECK(MessageContains(problems, "no colour space tag expresses"));
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(EnvmapDomeSeesTheSameImageAsMitsubaForAnyYaw) {
  // Ported: for scale, yaw and translation, the dome frame maps directions to
  // the same image coordinates as Mitsuba's lookup.
  for (double yaw : {0.0, 30.0, -43.9, 90.0, 180.0, 271.0}) {
    SceneDescription scene;
    Problems problems;
    CHECK(Read("<emitter type=\"envmap\"><string name=\"filename\" value=\"a.exr\"/>"
               "<transform name=\"to_world\"><scale value=\"3\"/><rotate y=\"1\" angle=\"" +
                   std::to_string(yaw) +
                   "\"/><translate x=\"5\" z=\"-2\"/></transform></emitter>",
               &scene, &problems));
    const LightDesc& l = scene.lights.at(0);
    const Mat4 to_world = usd_scene_import::Mat4Multiply(
        usd_scene_import::TranslateMatrix(5, 0, -2),
        usd_scene_import::Mat4Multiply(usd_scene_import::RotateMatrix(yaw, 0, 1, 0),
                                       usd_scene_import::ScaleMatrix(3, 3, 3)));
    for (const Vec3& d : {Vec3{1, 0, 0}, Vec3{0.3, 0.5, -0.8}, Vec3{-0.6, -0.2, 0.1},
                          Vec3{0.05, 0.99, 0.02}, Vec3{-0.4, 0.1, 0.9}})
      CheckUvNear(d, to_world, l.local);
  }
}

TEST(EnvmapConventionOnKnownDirections) {
  // Ported: image centre is +z, a quarter is +x, the seam is -z, the top row is up.
  double u, v;
  const Mat4 id = usd_scene_import::Mat4Identity();
  MitsubaEnvmapUv({0, 0, 1}, id, &u, &v);
  CHECK_NEAR(u, 0.5, 1e-9);
  MitsubaEnvmapUv({1, 0, 0}, id, &u, &v);
  CHECK_NEAR(u, 0.25, 1e-9);
  MitsubaEnvmapUv({0, 1, 0}, id, &u, &v);
  CHECK_NEAR(v, 0.0, 1e-9);
}

TEST(EnvmapMirrorWarnsAndIsAuthoredUnmirrored) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"envmap\"><string name=\"filename\" value=\"a.exr\"/><transform "
             "name=\"to_world\"><scale x=\"-1\"/></transform></emitter>",
             &scene, &problems));
  CHECK(MessageContains(problems, "mirrors"));
  CHECK_NEAR(usd_scene_import::Mat3Determinant(scene.lights.at(0).local), 1.0, 1e-9);
}

TEST(EnvmapProblems) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"envmap\"/>", &scene, &problems));
  CHECK(scene.lights.empty());
  CHECK(MessageContains(problems, "without a filename"));
  CHECK(Read("<emitter type=\"envmap\"><string name=\"filename\" value=\"a.png\"/></emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 1u);
  CHECK(MessageContains(problems, "8-bit"));
  CHECK(Read("<emitter type=\"envmap\"><string name=\"filename\" value=\"a.exr\"/><float "
             "name=\"scale\" value=\"-2\"/></emitter>",
             &scene, &problems));
  CHECK(scene.lights.empty());
}

TEST(EnvmapInAnIncludedFileIsRelativeToTheRootFolder) {
  MemoryFiles fs;
  fs.files["d/parts/env.xml"] =
      "<scene version=\"3.0.0\"><emitter type=\"envmap\"><string name=\"filename\" "
      "value=\"tex/e.hdr\"/></emitter></scene>";
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<include filename=\"parts/env.xml\"/>", &scene, &problems, fs.Options()));
  CHECK_EQ(scene.lights.size(), 1u);
  if (!scene.lights.empty()) CHECK_EQ(scene.lights[0].texture, std::string("parts/tex/e.hdr"));
}

// ---- point, spot, directional

TEST(PointLightPositionAndIntensity) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"point\" id=\"lamp\"><point name=\"position\" x=\"1\" y=\"2\" "
             "z=\"3\"/><rgb name=\"intensity\" value=\"100, 50, 0\"/></emitter>"
             "<emitter type=\"point\"><transform name=\"to_world\"><scale value=\"7\"/>"
             "<translate x=\"4\"/></transform><spectrum name=\"intensity\" value=\"2\"/></emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 2u);
  const LightDesc& a = scene.lights.at(0);
  CHECK(a.kind == LightDesc::Kind::kPoint);
  CHECK_VEC(Apply(a.local, {0, 0, 0}), (Vec3{1, 2, 3}));
  CHECK_VEC(a.radiance, (Vec3{100, 50, 0}));
  // Translation only: a scale in to_world does not resize anything.
  CHECK_VEC(Apply(scene.lights.at(1).local, {0, 0, 0}), (Vec3{4, 0, 0}));
  CHECK_VEC(TransformDirection(scene.lights.at(1).local, {1, 0, 0}), (Vec3{1, 0, 0}));
  CHECK_NEAR(scene.lights.at(1).radiance[0], 2 * 1.20479, 4e-4);  // equal-energy white
  CHECK_NEAR(scene.lights.at(1).radiance[2], 2 * 0.908916, 4e-4);
}

TEST(SpotLightPointsAlongLocalPlusZAndHasTheDocumentedDefaults) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"spot\"><transform name=\"to_world\"><lookat origin=\"0, 5, 0\" "
             "target=\"0, 0, 0\" up=\"0, 0, 1\"/></transform></emitter>",
             &scene, &problems));
  const LightDesc& l = scene.lights.at(0);
  CHECK(l.kind == LightDesc::Kind::kSpot);
  CHECK_VEC(Apply(l.local, {0, 0, 0}), (Vec3{0, 5, 0}));
  CHECK_VEC(Shines(l), (Vec3{0, -1, 0}));  // towards the target
  CHECK_NEAR(usd_scene_import::Mat3Determinant(l.local), 1.0, 1e-9);
  CHECK_NEAR(l.cutoff_angle, 20.0, 1e-12);
  CHECK_NEAR(l.beam_width, 15.0, 1e-12);  // 3/4 of the cutoff
  CHECK_VEC(l.radiance, (Vec3{1, 1, 1}));  // the documented default intensity
  CHECK_EQ(CountWarnings(problems), 0);
}

TEST(SpotLightConeAndWarnings) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"spot\"><float name=\"cutoff_angle\" value=\"30\"/><float "
             "name=\"beam_width\" value=\"10\"/></emitter>",
             &scene, &problems));
  CHECK_NEAR(scene.lights.at(0).cutoff_angle, 30.0, 1e-12);
  CHECK_NEAR(scene.lights.at(0).beam_width, 10.0, 1e-12);
  // A beam wider than the cutoff is clamped to it (no falloff).
  CHECK(Read("<emitter type=\"spot\"><float name=\"cutoff_angle\" value=\"30\"/><float "
             "name=\"beam_width\" value=\"50\"/></emitter>",
             &scene, &problems));
  CHECK_NEAR(scene.lights.at(0).beam_width, 30.0, 1e-12);
  CHECK(Read("<emitter type=\"spot\"><float name=\"cutoff_angle\" value=\"-3\"/></emitter>",
             &scene, &problems));
  CHECK_NEAR(scene.lights.at(0).cutoff_angle, 20.0, 1e-12);
  CHECK(MessageContains(problems, "cutoff_angle"));
  CHECK(Read("<emitter type=\"spot\"><texture type=\"bitmap\" name=\"texture\"/></emitter>",
             &scene, &problems));
  CHECK(MessageContains(problems, "projected texture"));
}

TEST(DirectionalLightShinesAlongItsDirection) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"directional\"><vector name=\"direction\" x=\"0\" y=\"-1\" z=\"0\"/>"
             "<rgb name=\"irradiance\" value=\"3\"/></emitter>",
             &scene, &problems));
  const LightDesc& l = scene.lights.at(0);
  CHECK(l.kind == LightDesc::Kind::kDirectional);
  CHECK_VEC(Shines(l), (Vec3{0, -1, 0}));
  CHECK_VEC(l.radiance, (Vec3{3, 3, 3}));
  // Default: radiates towards +Z, with or without to_world.
  CHECK(Read("<emitter type=\"directional\"><rgb name=\"irradiance\" value=\"1\"/></emitter>",
             &scene, &problems));
  CHECK_VEC(Shines(scene.lights.at(0)), (Vec3{0, 0, 1}));
  CHECK(Read("<emitter type=\"directional\"><transform name=\"to_world\"><rotate x=\"1\" "
             "angle=\"90\"/></transform><rgb name=\"irradiance\" value=\"1\"/></emitter>",
             &scene, &problems));
  CHECK_VEC(Shines(scene.lights.at(0)), (Vec3{0, -1, 0}));  // +z turned 90 degrees about x
  CHECK(Read("<emitter type=\"directional\"><vector name=\"direction\" x=\"0\" y=\"0\" "
             "z=\"0\"/></emitter>",
             &scene, &problems));
  CHECK(scene.lights.empty());
}

// ---- sun and sky

TEST(SunskyIsADistantSunAndAUniformSkyWithAnApproximationWarning) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"sunsky\"><vector name=\"sun_direction\" x=\"0\" y=\"1\" z=\"0\"/>"
             "<float name=\"sun_scale\" value=\"2\"/><float name=\"sky_scale\" value=\"0.5\"/>"
             "</emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 2u);
  const LightDesc& sun = scene.lights.at(0);
  const LightDesc& sky = scene.lights.at(1);
  CHECK(sun.kind == LightDesc::Kind::kDirectional);
  CHECK_VEC(Shines(sun), (Vec3{0, -1, 0}));  // away from the sun
  CHECK_NEAR(sun.radiance[0], kSunIrradiance * 2, 1e-12);
  CHECK(sky.kind == LightDesc::Kind::kDome);
  CHECK_NEAR(sky.radiance[2], kSkyRadiance[2] * 0.5, 1e-12);
  CHECK(MessageContains(problems, "approximated"));
}

TEST(SunskySwitchesAndMissingSunDirection) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"sunsky\"><vector name=\"sun_direction\" x=\"1\" y=\"0\" z=\"0\"/>"
             "<float name=\"sun_scale\" value=\"0\"/></emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 1u);
  CHECK(scene.lights.at(0).kind == LightDesc::Kind::kDome);
  CHECK(Read("<emitter type=\"sunsky\"><float name=\"sky_scale\" value=\"0\"/></emitter>",
             &scene, &problems));
  CHECK(scene.lights.empty());
  CHECK(MessageContains(problems, "no sun_direction"));
}

TEST(SunAndSkyOf06AreUpgradedAndMapped) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read05("<emitter type=\"sun\"><vector name=\"sunDirection\" x=\"1\" y=\"1\" z=\"0\"/>"
               "<float name=\"scale\" value=\"2\"/></emitter><emitter type=\"sky\"/>",
               &scene, &problems));
  CHECK_EQ(scene.lights.size(), 2u);
  CHECK(scene.lights.at(0).kind == LightDesc::Kind::kDirectional);
  CHECK_NEAR(scene.lights.at(0).radiance[0], kSunIrradiance * 2, 1e-12);
  const Vec3 shine = Shines(scene.lights.at(0));
  CHECK_NEAR(shine[0], -std::sqrt(0.5), 1e-9);
  CHECK_NEAR(shine[1], -std::sqrt(0.5), 1e-9);
  CHECK(scene.lights.at(1).kind == LightDesc::Kind::kDome);
}

// ---- spectra

TEST(SpectrumAndBlackbodyValues) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"constant\"><spectrum name=\"radiance\" value=\"400:1, 700:1\"/>"
             "</emitter>",
             &scene, &problems));
  const Vec3 rgb = scene.lights.at(0).radiance;
  CHECK(rgb[0] > rgb[2]);  // red-yellow band only
  CHECK(MessageContains(problems, "tabulated spectrum"));
  CHECK(Read("<emitter type=\"constant\"><blackbody name=\"radiance\" temperature=\"3000\"/>"
             "</emitter>",
             &scene, &problems));
  const Vec3 warm = scene.lights.at(0).radiance;
  CHECK_NEAR(usd_scene_import::Luminance(warm), 1.0, 1e-9);
  CHECK(warm[0] > warm[2]);
  CHECK(MessageContains(problems, "blackbody"));
  CHECK(Read05("<emitter type=\"constant\"><blackbody name=\"radiance\" temperature=\"3000\" "
               "scale=\"4\"/></emitter>",
               &scene, &problems));
  CHECK_NEAR(usd_scene_import::Luminance(scene.lights.at(0).radiance), 4.0, 1e-9);
}

TEST(UnusableSpectraDropTheEmitterWithAWarning) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"constant\"><spectrum name=\"radiance\" filename=\"d65.spd\"/>"
             "</emitter>",
             &scene, &problems));
  CHECK(scene.lights.empty());
  CHECK(MessageContains(problems, "spectrum that is a file"));
  CHECK(Read("<emitter type=\"constant\"><blackbody name=\"radiance\" temperature=\"10\"/></emitter>",
             &scene, &problems));
  CHECK(scene.lights.empty());
  CHECK(MessageContains(problems, "outside 1000 to 40000"));
  CHECK(Read("<emitter type=\"constant\"><spectrum name=\"radiance\" value=\"700:1, 400:1\"/>"
             "</emitter>",
             &scene, &problems));
  CHECK(scene.lights.empty());
  CHECK(Read("<emitter type=\"constant\"><string name=\"radiance\" value=\"#ff8000\"/></emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 1u);
  CHECK_NEAR(scene.lights.at(0).radiance[0], 1.0, 1e-9);
  CHECK_NEAR(scene.lights.at(0).radiance[2], 0.0, 1e-9);
}

TEST(SpectrumTextAndHexParsing) {
  std::vector<double> w, v;
  CHECK(ParseSpectrumText("0.5", &w, &v));
  CHECK(w.empty());
  CHECK_EQ(v.size(), 1u);
  CHECK(ParseSpectrumText("400:0.1, 500:0.2 700:0.3", &w, &v));
  CHECK_EQ(w.size(), 3u);
  CHECK_NEAR(v[2], 0.3, 1e-12);
  CHECK(!ParseSpectrumText("", &w, &v));
  CHECK(!ParseSpectrumText("a.spd", &w, &v));
  CHECK(!ParseSpectrumText("1 2", &w, &v));
  CHECK(!ParseSpectrumText("400:x", &w, &v));
  CHECK(!ParseSpectrumText("-1", &w, &v));
  Vec3 c{};
  CHECK(ParseHexColor("#ffffff", &c));
  CHECK_NEAR(c[1], 1.0, 1e-9);
  CHECK(!ParseHexColor("ffffff", &c));
  CHECK(!ParseHexColor("#ggg000", &c));
}

// ---- not supported, and what is reported

TEST(UnsupportedEmittersAreDroppedWithoutQuotingTheFile) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"projector\"/><emitter type=\"directionalarea\"/><emitter "
             "type=\"MARKER_xyz\"/><emitter type=\"area\"/>",
             &scene, &problems));
  CHECK(scene.lights.empty());
  CHECK(MessageContains(problems, "\"projector\""));
  CHECK(MessageContains(problems, "\"directionalarea\""));
  CHECK(MessageContains(problems, "an unrecognised"));
  CHECK(MessageContains(problems, "outside a shape"));
  CHECK(!MessageContains(problems, "MARKER_xyz"));
}

// Approximations and defaults are reported but are not dropped elements, so
// invalidValues=refuse does not refuse them.
TEST(ApproximationsAreNotDropped) {
  // Whether the messages with `text` are dropped ones; a missing message fails.
  auto dropped = [](const Problems& problems, const std::string& text) {
    bool found = false, any = false;
    for (const auto& p : problems)
      if (p.message.find(text) != std::string::npos) {
        found = true;
        any = any || p.dropped;
      }
    if (!found) test_support::Fail(__FILE__, __LINE__, "no message with " + text);
    return any;
  };
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"constant\"><spectrum name=\"radiance\" value=\"400:1, 700:1\"/>"
             "</emitter><emitter type=\"point\"><blackbody name=\"intensity\" "
             "temperature=\"3000\"/></emitter><emitter type=\"sunsky\"/>"
             "<emitter type=\"directional\"/><emitter type=\"envmap\"><string name=\"filename\" "
             "value=\"sky.png\"/></emitter><shape type=\"cube\">" + Area("") + "</shape>"
             "<shape type=\"sphere\"><transform name=\"to_world\"><scale x=\"2\"/></transform>"
             "</shape>",
             &scene, &problems));
  CHECK(!dropped(problems, "tabulated spectrum is reduced"));
  CHECK(!dropped(problems, "blackbody spectrum is reduced"));
  CHECK(!dropped(problems, "sun and sky emitter is approximated"));
  CHECK(!dropped(problems, "has no irradiance and 1 is used"));
  CHECK(!dropped(problems, "8-bit envmap"));
  CHECK(!dropped(problems, "has no radiance and 1 is used"));
  CHECK(!dropped(problems, "tessellated mesh"));
  // Not an approximation: a sun without a direction is dropped.
  CHECK(dropped(problems, "no sun_direction"));
  // A bsdf colour given as a tabulated spectrum.
  CHECK(Read("<shape type=\"rectangle\"><bsdf type=\"diffuse\"><spectrum name=\"reflectance\" "
             "value=\"400:0.5, 700:0.5\"/></bsdf></shape>",
             &scene, &problems));
  CHECK(!dropped(problems, "tabulated spectrum is reduced"));
}

TEST(SeveralDomesWarn) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<emitter type=\"constant\"/><emitter type=\"envmap\"><string name=\"filename\" "
             "value=\"a.exr\"/></emitter>",
             &scene, &problems));
  CHECK_EQ(scene.lights.size(), 2u);
  CHECK(MessageContains(problems, "several dome lights"));
}

int main() { return RUN_ALL_TESTS(); }
