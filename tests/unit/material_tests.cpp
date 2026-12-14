// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Mitsuba bsdfs and textures to OpenPBR surfaces: scene text to
// SceneDescription::materials. Every expected value is derived in a comment
// next to it.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "mitsuba/coating.h"
#include "mitsuba/materials.h"
#include "mitsuba/parser.h"
#include "mitsuba/plastic.h"
#include "test_helpers.h"
#include "usd_scene_import/io/conductor.h"
#include "usd_scene_import/io/microfacet.h"

using namespace usd_mitsuba;
using namespace helpers;
using usd_scene_import::SurfaceInput;
using usd_scene_import::SurfaceSpec;
using usd_scene_import::TextureNode;
using usd_scene_import::TexturePtr;

namespace {

bool Read(const std::string& body, SceneDescription* scene, Problems* problems,
          const std::string& version = "3.0.0", ParseOptions options = ParseOptions()) {
  const std::string sensor =
      body.find("<sensor") == std::string::npos ? "<sensor type=\"perspective\"/>" : "";
  problems->clear();
  return ParseMitsubaScene("<scene version=\"" + version + "\">" + body + sensor + "</scene>",
                           options, scene, problems);
}

// The inputs of one open_pbr_surface by name, as a reader of the tests sees them:
// whether the input is set, its constant value and its texture.
struct FloatView {
  bool set = false;
  double value = 0;
  TexturePtr texture;
  bool IsConstant() const { return set && !texture; }
};
struct ColorView {
  bool set = false;
  Vec3 value{0, 0, 0};
  TexturePtr texture;
  bool IsConstant() const { return set && !texture; }
};

FloatView FloatOf(const SurfaceSpec& s, const char* name) {
  FloatView v;
  if (const SurfaceInput* in = s.Find(name)) {
    v.set = true;
    v.value = in->value.constant[0];
    v.texture = in->value.texture;
  }
  return v;
}

ColorView ColorOf(const SurfaceSpec& s, const char* name) {
  ColorView v;
  if (const SurfaceInput* in = s.Find(name)) {
    v.set = true;
    v.value = in->value.constant;
    v.texture = in->value.texture;
  }
  return v;
}

struct ParamsView {
  explicit ParamsView(const SurfaceSpec& s)
      : base_weight(FloatOf(s, "base_weight")),
        base_color(ColorOf(s, "base_color")),
        base_metalness(FloatOf(s, "base_metalness")),
        specular_weight(FloatOf(s, "specular_weight")),
        specular_color(ColorOf(s, "specular_color")),
        specular_roughness(FloatOf(s, "specular_roughness")),
        specular_ior(FloatOf(s, "specular_ior")),
        specular_roughness_anisotropy(FloatOf(s, "specular_roughness_anisotropy")),
        transmission_weight(FloatOf(s, "transmission_weight")),
        transmission_color(ColorOf(s, "transmission_color")),
        fuzz_weight(FloatOf(s, "fuzz_weight")),
        coat_weight(FloatOf(s, "coat_weight")),
        coat_color(ColorOf(s, "coat_color")),
        coat_roughness(FloatOf(s, "coat_roughness")),
        coat_ior(FloatOf(s, "coat_ior")),
        coat_darkening(FloatOf(s, "coat_darkening")),
        emission_luminance(FloatOf(s, "emission_luminance")),
        geometry_opacity(FloatOf(s, "geometry_opacity")),
        geometry_normal(FloatOf(s, "geometry_normal")),
        geometry_tangent(FloatOf(s, "geometry_tangent")),
        thin_walled(s.Find("geometry_thin_walled") != nullptr &&
                    s.Find("geometry_thin_walled")->value.constant[0] != 0) {}
  FloatView base_weight;
  ColorView base_color;
  FloatView base_metalness, specular_weight;
  ColorView specular_color;
  FloatView specular_roughness, specular_ior, specular_roughness_anisotropy, transmission_weight;
  ColorView transmission_color;
  FloatView fuzz_weight, coat_weight;
  ColorView coat_color;
  FloatView coat_roughness, coat_ior, coat_darkening, emission_luminance, geometry_opacity, geometry_normal,
      geometry_tangent;
  bool thin_walled;
};

// A scene with one cube that carries `bsdf` (XML) as its bsdf.
struct One {
  SceneDescription scene;
  Problems problems;
  bool ok = false;
  explicit One(const std::string& bsdf, const std::string& version = "3.0.0",
               const std::string& before = "") {
    ok = Read(before + "<shape type=\"cube\">" + bsdf + "</shape>", &scene, &problems, version);
  }
  const SurfaceSpec* Tree() const {
    if (!ok || scene.shapes.empty() || scene.shapes[0].material < 0) return nullptr;
    return &scene.materials[static_cast<size_t>(scene.shapes[0].material)].surface;
  }
  // The inputs of the surface (which must not be a mix).
  ParamsView P() const {
    static const SurfaceSpec empty;
    const SurfaceSpec* t = Tree();
    return ParamsView(t && !t->mix ? *t : empty);
  }
  bool Supported() const { return Tree() != nullptr; }
};

constexpr double kEps = 1e-9;

bool Dropped(const Problems& problems, const std::string& text) {
  for (const auto& p : problems)
    if (p.dropped && p.message.find(text) != std::string::npos) return true;
  return false;
}

bool Noted(const Problems& problems, const std::string& text) {
  for (const auto& p : problems)
    if (!p.dropped && p.message.find(text) != std::string::npos) return true;
  return false;
}

std::string Rgb(const char* name, double r, double g, double b) {
  return std::string("<rgb name=\"") + name + "\" value=\"" + std::to_string(r) + ", " +
         std::to_string(g) + ", " + std::to_string(b) + "\"/>";
}

std::string Float(const char* name, double v) {
  return std::string("<float name=\"") + name + "\" value=\"" + std::to_string(v) + "\"/>";
}

std::string Str(const char* name, const std::string& v) {
  return std::string("<string name=\"") + name + "\" value=\"" + v + "\"/>";
}

// Evaluates a graph of constants and arithmetic on one texel: every image
// node reads `texel`.
Vec3 EvalAt(const TextureNode& t, const Vec3& texel) {
  using K = TextureNode::Kind;
  using O = TextureNode::Op;
  if (t.kind == K::kImage) return texel;
  if (t.kind == K::kConstant)
    return t.type == usd_scene_import::ValueType::kFloat ? Vec3{t.value[0], t.value[0], t.value[0]}
                                                         : t.value;
  CHECK(t.kind == K::kBinary && t.inputs.size() == 2);
  const Vec3 a = EvalAt(*t.inputs[0], texel), b = EvalAt(*t.inputs[1], texel);
  Vec3 out{0, 0, 0};
  for (int i = 0; i < 3; ++i) {
    switch (t.op) {
      case O::kAdd: out[i] = a[i] + b[i]; break;
      case O::kSubtract: out[i] = a[i] - b[i]; break;
      case O::kMultiply: out[i] = a[i] * b[i]; break;
      case O::kDivide: out[i] = a[i] / b[i]; break;
      case O::kPower: out[i] = std::pow(a[i], b[i]); break;
      case O::kMin: out[i] = std::min(a[i], b[i]); break;
      case O::kMax: out[i] = std::max(a[i], b[i]); break;
    }
  }
  return out;
}

// Applies a texture's coordinate map to a point.
void Map(const usd_scene_import::Affine2& m, double u, double v, double* a, double* b) {
  *a = m.a * u + m.c * v + m.e;
  *b = m.b * u + m.d * v + m.f;
}

}  // namespace

// ---- diffuse

TEST(DiffuseIsABaseColourWithoutASpecularLayer) {
  One m("<bsdf type=\"diffuse\">" + Rgb("reflectance", 0.2, 0.3, 0.4) + "</bsdf>");
  CHECK(m.Supported());
  CHECK_VEC(m.P().base_color.value, (Vec3{0.2, 0.3, 0.4}));
  CHECK(m.P().specular_weight.IsConstant());
  CHECK_NEAR(m.P().specular_weight.value, 0, 0);  // Mitsuba's diffuse has no gloss
  CHECK(!Dropped(m.problems, "not imported"));
}

TEST(DiffuseDefaultsToHalfGreyAndAShapeWithoutABsdfUsesTheDefaultMaterial) {
  One m("<bsdf type=\"diffuse\"/>");
  CHECK_VEC(m.P().base_color.value, (Vec3{0.5, 0.5, 0.5}));
  One none("");
  CHECK_EQ(none.scene.shapes[0].material, -1);
  CHECK(!none.Supported());
  // The authored default is the same surface.
  CHECK_VEC(ParamsView(DefaultSurface()).base_color.value, (Vec3{0.5, 0.5, 0.5}));
  CHECK_NEAR(ParamsView(DefaultSurface()).specular_weight.value, 0, 0);
}

TEST(RoughDiffuseIsDiffuseWithANote) {
  One m("<bsdf type=\"roughdiffuse\">" + Rgb("reflectance", 0.6, 0.6, 0.6) + Float("alpha", 0.3) +
        "</bsdf>");
  CHECK(m.Supported());
  CHECK_VEC(m.P().base_color.value, (Vec3{0.6, 0.6, 0.6}));
  CHECK(Noted(m.problems, "roughdiffuse"));
  CHECK(!Dropped(m.problems, "not imported"));  // alpha was read, so nothing is left over
}

TEST(OldDiffuseReflectanceNameIsUpgraded) {
  One m("<bsdf type=\"diffuse\">" + Rgb("diffuseReflectance", 0.1, 0.2, 0.3) + "</bsdf>", "0.5.0");
  CHECK_VEC(m.P().base_color.value, (Vec3{0.1, 0.2, 0.3}));
}

TEST(ReflectanceSpectraAreSeenUnderD65) {
  // Mitsuba's RGB variants (scalar_rgb): a reflectance spectrum is its colour
  // under D65 (flat 0.5 is grey, not equal-energy white), a uniform one is grey.
  One flat("<bsdf type=\"diffuse\"><spectrum name=\"reflectance\" "
           "value=\"400:0.5, 500:0.5, 600:0.5, 700:0.5\"/></bsdf>");
  for (int i = 0; i < 3; ++i) CHECK_NEAR(flat.P().base_color.value[i], 0.4985, 0.004);
  One ramp("<bsdf type=\"diffuse\"><spectrum name=\"reflectance\" value=\"400:0, 700:1\"/>"
           "</bsdf>");
  // Mitsuba: (0.804148, 0.476456, 0.136042).
  CHECK_NEAR(ramp.P().base_color.value[0], 0.804, 0.01);
  CHECK_NEAR(ramp.P().base_color.value[1], 0.476, 0.01);
  CHECK_NEAR(ramp.P().base_color.value[2], 0.136, 0.01);
  One uniform("<bsdf type=\"diffuse\"><spectrum name=\"reflectance\" value=\"0.5\"/></bsdf>");
  CHECK_VEC(uniform.P().base_color.value, (Vec3{0.5, 0.5, 0.5}));
}

TEST(SrgbReflectanceIsDecoded) {
  // sRGB 0.5 is 0.21404 linear.
  One m("<bsdf type=\"diffuse\"><srgb name=\"reflectance\" value=\"0.5, 0.5, 0.5\"/></bsdf>");
  CHECK_NEAR(m.P().base_color.value[0], 0.214041, 1e-5);
}

// ---- refractive indices and roughness

TEST(NamedIorsFollowTheDocumentationTable) {
  double v = 0;
  CHECK(NamedIor("bk7", &v));
  CHECK_NEAR(v, 1.5046, kEps);
  CHECK(NamedIor("water", &v));
  CHECK_NEAR(v, 1.3330, kEps);
  CHECK(NamedIor("diamond", &v));
  CHECK_NEAR(v, 2.419, kEps);
  CHECK(NamedIor("vacuum", &v));
  CHECK_NEAR(v, 1.0, kEps);
  CHECK(NamedIor("polypropylene", &v));
  CHECK_NEAR(v, 1.49, kEps);
  CHECK(!NamedIor("unobtainium", &v));
  CHECK(!NamedIor("BK7", &v));  // names are lower case in the table
}

TEST(DielectricInteriorIndexReadsNestedSurfaces) {
  using Kind = DielectricIndex::Kind;
  DielectricIndex d = DielectricInteriorIndex(1.5, 1.000277);
  CHECK(d.kind == Kind::kAmbient);
  CHECK_NEAR(d.specular_ior, 1.5 / 1.000277, 1e-12);
  d = DielectricInteriorIndex(1.5, 1.333);  // glass in water
  CHECK(d.kind == Kind::kEmbedded);
  CHECK_NEAR(d.specular_ior, 1.5, 0);
  CHECK_NEAR(d.enclosing, 1.333, 0);
  d = DielectricInteriorIndex(0.763, 1);  // air in ice, written as a relative index
  CHECK(d.kind == Kind::kBubble);
  CHECK_NEAR(d.specular_ior, 1, 0);
  CHECK_NEAR(d.enclosing, 1 / 0.763, 1e-12);
  d = DielectricInteriorIndex(1, 1.31);  // the same bubble written with both sides
  CHECK(d.kind == Kind::kEmbedded);
  CHECK_NEAR(d.specular_ior, 1, 0);
  d = DielectricInteriorIndex(1, 1.000277);  // vacuum in air: no bubble
  CHECK(d.kind == Kind::kAmbient);
}

TEST(RelativeIorIsIntOverExt) {
  // Against the ambient medium the index is the ratio: water in vacuum is
  // 1.333. Inside a denser medium (ext_ior 1.25) it is the interior's own
  // index, 1.5, for renderers that divide by the enclosing material's index.
  One a("<bsdf type=\"dielectric\">" + Float("int_ior", 1.5) + Float("ext_ior", 1.25) + "</bsdf>");
  CHECK_NEAR(a.P().specular_ior.value, 1.5, 1e-6);
  CHECK(Noted(a.problems, "not the ambient"));
  CHECK(Noted(a.problems, "no dielectric in the scene has the index 1.25 "));
  One thin("<bsdf type=\"thindielectric\">" + Float("int_ior", 1.5) + Float("ext_ior", 1.25) +
           "</bsdf>");
  CHECK_NEAR(thin.P().specular_ior.value, 1.2, 1e-6);  // a sheet keeps the ratio
  One b("<bsdf type=\"dielectric\">" + Str("int_ior", "water") + Str("ext_ior", "vacuum") +
        "</bsdf>");
  CHECK_NEAR(b.P().specular_ior.value, 1.333, kEps);
  One defaults("<bsdf type=\"dielectric\"/>");
  CHECK_NEAR(defaults.P().specular_ior.value, 1.5046 / 1.000277, 1e-9);
}

TEST(AnUnknownIorNameIsReportedAndTheDefaultIsUsed) {
  One m("<bsdf type=\"dielectric\">" + Str("int_ior", "unobtainium") + "</bsdf>");
  CHECK(Dropped(m.problems, "index of refraction names"));
  CHECK(m.Supported());
  CHECK_NEAR(m.P().specular_ior.value, 1.5046 / 1.000277, 1e-9);
  // The name from the file is not repeated in the message.
  CHECK(!MessageContains(m.problems, "unobtainium"));
}

TEST(AlphaIsOpenPbrRoughnessSquared) {
  // alpha 0.09 is roughness 0.3 (ported).
  const std::string ggx = Str("distribution", "ggx");
  One m("<bsdf type=\"roughdielectric\">" + ggx + Float("alpha", 0.09) + "</bsdf>");
  CHECK_NEAR(m.P().specular_roughness.value, 0.3, 1e-12);
  CHECK(!m.P().specular_roughness_anisotropy.set);
  // The default alpha is 0.1.
  One d("<bsdf type=\"roughdielectric\">" + ggx + "</bsdf>");
  CHECK_NEAR(d.P().specular_roughness.value, std::sqrt(0.1), 1e-12);
  // A smooth dielectric has roughness 0, set explicitly (OpenPBR's default is 0.3).
  One s("<bsdf type=\"dielectric\"/>");
  CHECK(s.P().specular_roughness.IsConstant());
  CHECK_NEAR(s.P().specular_roughness.value, 0, 0);
}

TEST(AnisotropicAlphaSplitsIntoRoughnessAndAnisotropy) {
  // alpha_u 0.2, alpha_v 0.1: anisotropy 0.5 (see the core's tests).
  const std::string ggx = Str("distribution", "ggx");
  One m("<bsdf type=\"roughconductor\">" + ggx + Float("alpha_u", 0.2) + Float("alpha_v", 0.1) +
        "</bsdf>");
  CHECK_NEAR(m.P().specular_roughness_anisotropy.value, 0.5, 1e-12);
  // OpenPBR's mapping: r^4 = (alpha_u^2 + alpha_v^2) / 2.
  CHECK_NEAR(m.P().specular_roughness.value * m.P().specular_roughness.value,
             std::sqrt((0.04 + 0.01) / 2), 1e-9);
  CHECK(!m.P().geometry_tangent.texture);
  // alpha_v larger: the same split, along a tangent turned by 90 degrees
  // (geometry_tangent is the bitangent), without a note.
  One s("<bsdf type=\"roughconductor\">" + ggx + Float("alpha_u", 0.1) + Float("alpha_v", 0.2) +
        "</bsdf>");
  CHECK_NEAR(s.P().specular_roughness_anisotropy.value, 0.5, 1e-12);
  CHECK(!Noted(s.problems, "long axis"));
  const TexturePtr tangent = s.P().geometry_tangent.texture;
  CHECK(tangent && tangent->kind == usd_scene_import::TextureNode::Kind::kBitangent);
  // The same for Mitsuba 0.6's phong and ward lobes.
  One w("<bsdf type=\"ward\">" + Float("alpha_u", 0.1) + Float("alpha_v", 0.3) + "</bsdf>");
  const TexturePtr ward = w.P().geometry_tangent.texture;
  CHECK(ward && ward->kind == usd_scene_import::TextureNode::Kind::kBitangent);
}

TEST(ABeckmannAlphaIsScaledByOneOverOnePointOne) {
  // Beckmann is Mitsuba's default distribution; ggx and the other names keep their alpha.
  const double k = 1.0 / 1.1;
  One beckmann("<bsdf type=\"roughconductor\">" + Str("distribution", "beckmann") +
               Float("alpha", 0.25) + "</bsdf>");
  CHECK_NEAR(beckmann.P().specular_roughness.value, std::sqrt(0.25 * k), 1e-12);
  One by_default("<bsdf type=\"roughconductor\">" + Float("alpha", 0.25) + "</bsdf>");
  CHECK_NEAR(by_default.P().specular_roughness.value, std::sqrt(0.25 * k), 1e-12);
  One ggx("<bsdf type=\"roughconductor\">" + Str("distribution", "ggx") + Float("alpha", 0.25) +
          "</bsdf>");
  CHECK_NEAR(ggx.P().specular_roughness.value, 0.5, 1e-12);
  One phong("<bsdf type=\"roughconductor\">" + Str("distribution", "phong") +
            Float("alpha", 0.25) + "</bsdf>");
  CHECK_NEAR(phong.P().specular_roughness.value, 0.5, 1e-12);
  // Both axes of an anisotropic alpha are mapped.
  One aniso("<bsdf type=\"roughconductor\">" + Float("alpha_u", 0.2) + Float("alpha_v", 0.1) +
            "</bsdf>");
  CHECK_NEAR(aniso.P().specular_roughness_anisotropy.value, 0.5, 1e-12);
  // OpenPBR's mapping: r^4 = (alpha_u^2 + alpha_v^2) / 2.
  CHECK_NEAR(std::pow(aniso.P().specular_roughness.value, 4), k * k * (0.04 + 0.01) / 2, 1e-9);
  CHECK(Noted(beckmann.problems, "GGX alpha"));
}

TEST(BeckmannIsRenderedAsGgxWithANoteGgxIsNot) {
  One beckmann("<bsdf type=\"roughconductor\">" + Str("distribution", "beckmann") + "</bsdf>");
  CHECK(Noted(beckmann.problems, "Beckmann"));
  One by_default("<bsdf type=\"roughdielectric\"/>");
  CHECK(Noted(by_default.problems, "Beckmann"));
  One ggx("<bsdf type=\"roughconductor\">" + Str("distribution", "ggx") + "</bsdf>");
  CHECK(!Noted(ggx.problems, "Beckmann"));
  One smooth("<bsdf type=\"conductor\"/>");
  CHECK(!Noted(smooth.problems, "Beckmann"));  // a smooth bsdf has no distribution
}

// ---- plastic

TEST(PlasticAlbedoMatchingTermsAreTheDerivedConstants) {
  // eta 1.5: Fdr_int from Mitsuba's fit at 1/eta, (1 - Fdr_ext) from the exact
  // Fresnel average, and the OpenPBR layer's albedo with alpha ~ 0 (ported).
  CHECK_NEAR(FresnelDiffuseReflectance(1 / 1.5), 0.596811, 1e-5);
  CHECK_NEAR(usd_scene_import::OpenPbrDielectricAlbedo(1.5, 0), 0.086220, 1e-5);
  const double fdr_int = 0.596811, t_ext = 0.908222, e_spec = 0.086220;
  const usd_scene_import::Vec3 rs{1, 0.379, 0.0135};
  for (bool nonlinear : {true, false}) {
    const PlasticBaseColor m = PlasticBaseColorFor(rs, PlasticInterface{1.5}, 0, nonlinear);
    for (int i = 0; i < 3; ++i) {
      const double expected =
          rs[i] / (1 - (nonlinear ? rs[i] : 1) * fdr_int) * t_ext * t_ext / 2.25 / (1 - e_spec);
      CHECK_NEAR(m.color[i], expected, 1e-5);
    }
    CHECK_EQ(m.clamped, 0);
  }
  const PlasticBaseColor nl = PlasticBaseColorFor(rs, PlasticInterface{1.5}, 0, true);
  CHECK_VEC(nl.color, (Vec3{0.995064, 0.196501, 0.005460}));
  // A linear plastic is close to the identity (the two interface terms differ slightly).
  const PlasticBaseColor lin = PlasticBaseColorFor(rs, PlasticInterface{1.5}, 0, false);
  for (int i = 0; i < 3; ++i) CHECK_NEAR(lin.color[i], rs[i], 0.005 * rs[i]);
}

TEST(PlasticAlbedoIsMonotonicAndClampsWithACount) {
  double previous = -1;
  for (int i = 0; i <= 20; ++i) {
    const double r = i / 20.0;
    const PlasticBaseColor m =
        PlasticBaseColorFor({r, r, r}, PlasticInterface{1.5, 0.01}, 0.01, true);
    CHECK(m.color[0] > previous);
    previous = m.color[0];
  }
  // At eta 3 the albedo of R = (1, 0.5, 0) needs more than 1 in the first channel.
  const PlasticBaseColor hot = PlasticBaseColorFor({1, 0.5, 0}, PlasticInterface{3}, 0, false);
  CHECK_EQ(hot.clamped, 1);
  CHECK_NEAR(hot.color[0], 1, 0);
}

TEST(RoughPlasticMapsIorAlbedoAndRoughness) {
  // Ported: diffuse (1, 0.5, 0), alpha 0.04, int 1.5, ext 1.25 (eta 1.2), nonlinear.
  One m("<bsdf type=\"roughplastic\">" + Rgb("diffuse_reflectance", 1, 0.5, 0) +
        Float("alpha", 0.04) + Float("int_ior", 1.5) + Float("ext_ior", 1.25) +
        "<boolean name=\"nonlinear\" value=\"true\"/>" + Str("distribution", "ggx") + "</bsdf>");
  const PlasticBaseColor expected =
      PlasticBaseColorFor({1, 0.5, 0}, PlasticInterface{1.2, 0.04}, 0.04, true);
  CHECK_VEC(m.P().base_color.value, expected.color);
  CHECK_NEAR(m.P().specular_weight.value, 1, 0);
  CHECK_NEAR(m.P().specular_ior.value, 1.2, 1e-6);
  CHECK_NEAR(m.P().specular_roughness.value, 0.2, 1e-12);  // sqrt(0.04)
  // R = 1 at eta 1.2 needs just under 1 with the rough interface's terms (the
  // smooth interface's would need more than 1).
  CHECK_NEAR(expected.color[0], 0.9995, 2e-4);
  CHECK_EQ(expected.clamped, 0);
  CHECK(!Noted(m.problems, "channel"));
  CHECK_EQ(PlasticBaseColorFor({1, 0.5, 0}, PlasticInterface{1.2}, 0.04, true).clamped, 1);
}

TEST(RoughPlasticTermsAreMitsubasSingleScatteringInterface) {
  // A nearly smooth interface gives the smooth terms: 1 - the Fresnel average
  // and the exact internal diffuse reflectance (Mitsuba's fit differs by 5e-4).
  const PlasticInterfaceTerms smooth = PlasticTermsFor({1.49, 0, false});
  CHECK_NEAR(smooth.transmittance, 0.909685, 1e-5);
  CHECK_NEAR(smooth.fdr_int, FresnelDiffuseReflectance(1 / 1.49), 0);
  for (bool beckmann : {false, true}) {
    const PlasticInterfaceTerms t = PlasticTermsFor({1.49, 0.002, beckmann});
    CHECK_NEAR(t.transmittance, smooth.transmittance, 1e-3);
    CHECK_NEAR(t.fdr_int, 1 - (1 - 0.090315) / (1.49 * 1.49), 2e-3);
    // At normal incidence the energy splits by the Fresnel reflectance.
    const MicrofacetEnergy e = RoughDielectricEnergy(1, 1.49, 0.002, beckmann);
    CHECK_NEAR(e.reflected, 0.038726, 1e-4);
    CHECK_NEAR(e.reflected + e.transmitted, 1, 1e-4);
  }
  // GGX alpha 0.2 (independent quadrature of the same terms: 0.9128, 0.4872):
  // the shadowed microfacets lose a fifth of the internal reflection.
  const PlasticInterfaceTerms ggx = PlasticTermsFor({1.49, 0.2, false});
  CHECK_NEAR(ggx.transmittance, 0.9154, 3e-3);
  CHECK_NEAR(ggx.fdr_int, 0.4873, 3e-3);
  // Beckmann's lighter tail loses less.
  const PlasticInterfaceTerms beckmann = PlasticTermsFor({1.49, 0.2, true});
  CHECK_NEAR(beckmann.fdr_int, 0.5637, 3e-3);
  // Energy never grows.
  for (double mu : {0.05, 0.3, 0.7, 1.0})
    for (double eta : {1.49, 1 / 1.49}) {
      const MicrofacetEnergy e = RoughDielectricEnergy(mu, eta, 0.5, false);
      CHECK(e.reflected >= 0 && e.transmitted >= 0 && e.reflected + e.transmitted <= 1 + 1e-9);
    }
}

TEST(RoughPlasticMatchesTheAlbedoOfItsRoughInterface) {
  // GGX alpha 0.2, R 0.5, linear: R / (1 - Fdr_int) T^2 / eta^2 with the rough
  // terms, a fifth below the match with the smooth interface's terms.
  One m("<bsdf type=\"roughplastic\">" + Str("distribution", "ggx") + Float("alpha", 0.2) +
        Float("int_ior", 1.49) + Float("ext_ior", 1) + Rgb("diffuse_reflectance", 0.5, 0.5, 0.5) +
        "</bsdf>");
  const PlasticInterfaceTerms t = PlasticTermsFor({1.49, 0.2, false});
  const double expected = 0.5 / (1 - t.fdr_int) * t.transmittance * t.transmittance /
                          (1.49 * 1.49) /
                          (1 - usd_scene_import::OpenPbrDielectricAlbedo(1.49, 0.2));
  CHECK_NEAR(m.P().base_color.value[0], expected, 1e-6);
  const double smooth_terms = PlasticBaseColorFor({0.5, 0.5, 0.5}, {1.49}, 0.2, false).color[0];
  CHECK(m.P().base_color.value[0] < 0.85 * smooth_terms);
  // Mitsuba's default distribution is Beckmann: its terms use Mitsuba's alpha,
  // OpenPBR's layer the mapped GGX alpha.
  One b("<bsdf type=\"roughplastic\">" + Float("alpha", 0.2) + Float("int_ior", 1.49) +
        Float("ext_ior", 1) + Rgb("diffuse_reflectance", 0.5, 0.5, 0.5) + "</bsdf>");
  const double ggx_alpha = BeckmannToGgxAlpha(0.2);  // the plugin's mapping
  CHECK_NEAR(b.P().base_color.value[0],
             PlasticBaseColorFor({0.5, 0.5, 0.5}, {1.49, 0.2, true}, ggx_alpha, false).color[0],
             1e-9);
  // A textured reflectance gets the same factor.
  CHECK_NEAR(PlasticLinearFactor({1.49, 0.2, false}, 0.2), expected / 0.5, 1e-9);
}

TEST(TexturedNonlinearPlasticGetsTheConstantSolvePerTexel) {
  // A bitmap diffuse_reflectance on a nonlinear Beckmann roughplastic (alpha
  // 0.1, eta 1.5): base_color = min(max(R / (offset - slope R), 0), 1).
  const std::string head = "<bsdf type=\"roughplastic\">" + Float("alpha", 0.1) +
                           Float("int_ior", 1.5) + Float("ext_ior", 1);
  const std::string tex = "<texture name=\"diffuse_reflectance\" type=\"bitmap\">" +
                          Str("filename", "wood.png") + "</texture>";
  One m(head + tex + "<boolean name=\"nonlinear\" value=\"true\"/></bsdf>");
  CHECK(!Noted(m.problems, "matched as a linear one"));
  const TexturePtr root = m.P().base_color.texture;
  CHECK(root != nullptr);
  // The graph: min(max(divide(image, subtract(offset, multiply(image, slope))), 0), 1).
  CHECK(root->kind == TextureNode::Kind::kBinary && root->op == TextureNode::Op::kMin);
  CHECK_NEAR(root->inputs[1]->value[0], 1, 0);
  const TextureNode& clamp_low = *root->inputs[0];
  CHECK(clamp_low.kind == TextureNode::Kind::kBinary && clamp_low.op == TextureNode::Op::kMax);
  CHECK_NEAR(clamp_low.inputs[1]->value[0], 0, 0);
  const TextureNode& ratio = *clamp_low.inputs[0];
  CHECK(ratio.kind == TextureNode::Kind::kBinary && ratio.op == TextureNode::Op::kDivide);
  CHECK(ratio.inputs[0]->kind == TextureNode::Kind::kImage);
  const TextureNode& denominator = *ratio.inputs[1];
  CHECK(denominator.kind == TextureNode::Kind::kBinary &&
        denominator.op == TextureNode::Op::kSubtract);
  const TextureNode& product = *denominator.inputs[1];
  CHECK(product.kind == TextureNode::Kind::kBinary && product.op == TextureNode::Op::kMultiply);
  CHECK(product.inputs[0] == ratio.inputs[0]);  // one image node, read twice
  const PlasticInterface mitsuba{1.5, 0.1, true};
  const double ggx_alpha = BeckmannToGgxAlpha(0.1);
  const PlasticNonlinearTerms k = PlasticNonlinearTermsFor(mitsuba, ggx_alpha);
  CHECK_NEAR(denominator.inputs[0]->value[0], k.offset, 1e-12);
  CHECK_NEAR(product.inputs[1]->value[0], k.slope, 1e-12);
  // Per texel, the graph is the constant path's solve.
  for (const Vec3& texel : {Vec3{0, 0.05, 0.2}, Vec3{0.35, 0.5, 0.65}, Vec3{0.8, 0.9, 1}}) {
    const PlasticBaseColor expected = PlasticBaseColorFor(texel, mitsuba, ggx_alpha, true);
    const Vec3 got = EvalAt(*root, texel);
    for (int i = 0; i < 3; ++i) CHECK_NEAR(got[i], expected.color[i], 1e-12);
  }
  // A constant of the same value converts to the same colour.
  One c(head + Rgb("diffuse_reflectance", 0.35, 0.5, 0.65) +
        "<boolean name=\"nonlinear\" value=\"true\"/></bsdf>");
  const Vec3 at = EvalAt(*root, {0.35, 0.5, 0.65});
  for (int i = 0; i < 3; ++i) CHECK_NEAR(c.P().base_color.value[i], at[i], 1e-9);
  // Nonlinear darkens a mid texel below the linear match of the same plastic.
  One lin(head + tex + "</bsdf>");
  const Vec3 linear = EvalAt(*lin.P().base_color.texture, {0.5, 0.5, 0.5});
  CHECK_NEAR(linear[0], PlasticBaseColorFor({0.5, 0.5, 0.5}, mitsuba, ggx_alpha, false).color[0],
             1e-12);
  CHECK(EvalAt(*root, {0.5, 0.5, 0.5})[0] < 0.8 * linear[0]);
}

TEST(SmoothPlasticDefaultsArePolypropyleneInAir) {
  One m("<bsdf type=\"plastic\"/>");
  CHECK_NEAR(m.P().specular_ior.value, 1.49 / 1.000277, 1e-9);
  CHECK_NEAR(m.P().specular_roughness.value, 0, 0);
  // Default diffuse reflectance 0.5 matched at eta 1.49.
  CHECK_VEC(m.P().base_color.value, PlasticBaseColorFor({0.5, 0.5, 0.5}, PlasticInterface{1.49 / 1.000277}, 0, false).color);
}

TEST(PlasticSpecularReflectanceTintsTheSpecularLayer) {
  One m("<bsdf type=\"plastic\">" + Rgb("specular_reflectance", 0.9, 0.8, 0.7) + "</bsdf>");
  CHECK_VEC(m.P().specular_color.value, (Vec3{0.9, 0.8, 0.7}));
  One white("<bsdf type=\"plastic\">" + Rgb("specular_reflectance", 1, 1, 1) + "</bsdf>");
  CHECK(!white.P().specular_color.set);
}

// ---- dielectrics

TEST(DielectricIsFullTransmissionWithTintsAndThinWall) {
  One m("<bsdf type=\"dielectric\">" + Rgb("specular_transmittance", 0.5, 0.6, 0.7) +
        Rgb("specular_reflectance", 0.9, 0.9, 0.9) + "</bsdf>");
  CHECK_NEAR(m.P().transmission_weight.value, 1, 0);
  CHECK_VEC(m.P().transmission_color.value, (Vec3{0.5, 0.6, 0.7}));
  CHECK_VEC(m.P().specular_color.value, (Vec3{0.9, 0.9, 0.9}));
  CHECK(!m.P().thin_walled);
  One thin("<bsdf type=\"thindielectric\"/>");
  CHECK(thin.P().thin_walled);
  CHECK_NEAR(thin.P().transmission_weight.value, 1, 0);
  One plain("<bsdf type=\"dielectric\"/>");
  CHECK(!plain.P().transmission_color.set);  // white is the default
  CHECK(!plain.P().specular_color.set);
}

TEST(RoughDielectricWithATexturedAlphaTakesTheSquareRootOfTheTexture) {
  One m("<bsdf type=\"roughdielectric\">" + Str("distribution", "ggx") +
        "<texture name=\"alpha\" type=\"bitmap\">" + Str("filename", "a.png") + "<boolean name=\"raw\" value=\"true\"/></texture></bsdf>");
  CHECK(m.P().specular_roughness.texture != nullptr);
  // roughness = sqrt(alpha * 1): a power of a product, with the image below.
  const TextureNode& t = *m.P().specular_roughness.texture;
  CHECK(t.kind == TextureNode::Kind::kBinary && t.op == TextureNode::Op::kPower);
  CHECK_NEAR(t.inputs[1]->value[0], 0.5, 0);
  const TextureNode& product = *t.inputs[0];
  CHECK(product.kind == TextureNode::Kind::kBinary && product.op == TextureNode::Op::kMultiply);
  CHECK_NEAR(product.inputs[1]->value[0], 1, 0);
  CHECK(product.inputs[0]->kind == TextureNode::Kind::kImage);
  CHECK(product.inputs[0]->image.color_space.empty());  // data
  CHECK(!Dropped(m.problems, "not imported"));
}

// ---- conductors

TEST(ConductorFromEtaAndKUsesF0AndTheEdgeTint) {
  // eta 2, k 0: F0 = (1/3)^2 = 1/9; specular_reflectance 0.5 scales the whole
  // Fresnel curve, so it is the specular weight and F0 stays 1/9.
  One m("<bsdf type=\"roughconductor\">" + Float("alpha", 0.25) + Rgb("eta", 2, 2, 2) +
        Rgb("k", 0, 0, 0) + Rgb("specular_reflectance", 0.5, 0.5, 0.5) +
        Str("distribution", "ggx") + "</bsdf>");
  CHECK_NEAR(m.P().base_metalness.value, 1, 0);
  CHECK_NEAR(m.P().base_color.value[0], 1.0 / 9, 1e-9);
  CHECK_NEAR(m.P().specular_weight.value, 0.5, 1e-12);
  CHECK_NEAR(m.P().specular_roughness.value, 0.5, 1e-12);
  usd_scene_import::ComplexIor ior;
  ior.eta = {2, 2, 2};
  ior.k = {0, 0, 0};
  CHECK_VEC(m.P().specular_color.value, usd_scene_import::ConductorF82Tint(ior));
}

TEST(ConductorWhoseEdgeTintWouldExceedOneMatchesTheExactAlbedo) {
  // eta 0.24873, k 0.3074 (the metal of Mitsuba's polarisation tutorial): F0 is
  // 0.398 but the reflectance is above 0.9 beyond about 60 degrees, so the edge
  // tint would be 1.39. The tint is 1 and F0 gives the exact albedo, 0.658,
  // where the exact F0 would give 0.427.
  const double eta = 0.24873, k = 0.30740;
  const double albedo = usd_scene_import::ConductorAlbedo(eta, k);
  CHECK_NEAR(albedo, 0.65774, 2e-4);
  One m("<bsdf type=\"conductor\"><spectrum name=\"eta\" value=\"0.24873\"/>"
        "<spectrum name=\"k\" value=\"0.30740\"/></bsdf>");
  const double f0 = m.P().base_color.value[0];
  CHECK_NEAR(f0 + (1 - f0) / 21, albedo, 1e-9);
  CHECK_NEAR(f0, 0.6406, 2e-4);
  // The tint is 1, so no specular_color is authored.
  CHECK(!m.P().specular_color.set);
  // Channels whose tint stays below 1 keep the exact F0 and tint: copper.
  usd_scene_import::ComplexIor cu;
  CHECK(usd_scene_import::FindNamedMetal("Cu", &cu));
  const auto fitted = usd_scene_import::ConductorOpenPbrInputs(cu, {1, 1, 1});
  const Vec3 cu_f0 = usd_scene_import::ConductorF0(cu);
  const Vec3 cu_tint = usd_scene_import::ConductorF82Tint(cu);
  for (int i = 0; i < 3; ++i)
    if (cu_tint[i] < 1) {
      CHECK_NEAR(fitted.base_color[i], cu_f0[i], 1e-12);
      CHECK_NEAR(fitted.specular_color[i], cu_tint[i], 1e-12);
    }
  // A specular_reflectance scale still goes to specular_weight, and the albedo
  // of the scaled curve is the scaled exact albedo.
  const auto scaled =
      usd_scene_import::ConductorOpenPbrInputs({{eta, eta, eta}, {k, k, k}}, {0.5, 0.5, 0.5});
  CHECK_NEAR(scaled.specular_weight, 0.5, 1e-12);
  CHECK_NEAR(scaled.base_color[0], f0, 1e-9);
}

TEST(ConductorWithoutAMaterialIsAMirrorInMitsuba3AndCopperInOldFiles) {
  One mirror("<bsdf type=\"conductor\">" + Str("material", "none") + "</bsdf>");
  CHECK_VEC(mirror.P().base_color.value, (Vec3{1, 1, 1}));
  CHECK(!mirror.P().specular_color.set);
  CHECK(!mirror.P().specular_weight.set);
  // A scaled mirror reflects that fraction at every angle.
  One scaled("<bsdf type=\"conductor\">" + Str("material", "none") +
             Rgb("specular_reflectance", 0.4, 0.4, 0.4) + "</bsdf>");
  CHECK_NEAR(scaled.P().specular_weight.value, 0.4, 1e-12);
  CHECK_VEC(scaled.P().base_color.value, (Vec3{1, 1, 1}));
  One by_default("<bsdf type=\"conductor\"/>");
  CHECK_VEC(by_default.P().base_color.value, (Vec3{1, 1, 1}));
  One legacy("<bsdf type=\"conductor\"/>", "0.6.0");
  usd_scene_import::ComplexIor cu;
  CHECK(usd_scene_import::FindNamedMetal("Cu", &cu));
  CHECK_VEC(legacy.P().base_color.value, usd_scene_import::ConductorF0(cu));
}

TEST(NamedConductorsComeFromTheMetalTable) {
  One ag("<bsdf type=\"conductor\">" + Str("material", "Ag") + "</bsdf>");
  usd_scene_import::ComplexIor ior;
  CHECK(usd_scene_import::FindNamedMetal("Ag", &ior));
  // Red and green: the exact F0 and edge tint. Blue: the tint would exceed 1,
  // so F0 is fitted to the albedo.
  const Vec3 ag_f0 = usd_scene_import::ConductorF0(ior);
  const Vec3 ag_tint = usd_scene_import::ConductorF82Tint(ior);
  for (int i = 0; i < 2; ++i) {
    CHECK_NEAR(ag.P().base_color.value[i], ag_f0[i], 1e-6);
    CHECK_NEAR(ag.P().specular_color.value[i], ag_tint[i], 1e-6);
  }
  CHECK_VEC(ag.P().base_color.value,
            usd_scene_import::ConductorOpenPbrInputs(ior, {1, 1, 1}).base_color);
  CHECK(!ag.P().specular_weight.set);  // no specular_reflectance scale
  CHECK(!Dropped(ag.problems, "table"));
  One palik("<bsdf type=\"conductor\">" + Str("material", "Au_palik") + "</bsdf>");
  CHECK(usd_scene_import::FindNamedMetal("Au", &ior));
  CHECK_VEC(palik.P().base_color.value,
            usd_scene_import::ConductorOpenPbrInputs(ior, {1, 1, 1}).base_color);
  // Silver's red channel is a strong reflector: F0 > 0.95.
  CHECK(ag.P().base_color.value[0] > 0.95);
  One bad("<bsdf type=\"conductor\">" + Str("material", "Unobtainium") + "</bsdf>");
  CHECK(Dropped(bad.problems, "table of metals"));
  CHECK(usd_scene_import::FindNamedMetal("Cu", &ior));
  CHECK_VEC(bad.P().base_color.value, usd_scene_import::ConductorF0(ior));
}

TEST(ConductorEtaAndKAreRelativeToExtEta) {
  // eta 3, ext_eta 1.5: relative eta 2, k 0 -> F0 1/9.
  One m("<bsdf type=\"conductor\">" + Rgb("eta", 3, 3, 3) + Rgb("k", 0, 0, 0) +
        Float("ext_eta", 1.5) + "</bsdf>");
  CHECK_NEAR(m.P().base_color.value[0], 1.0 / 9, 1e-9);
}

TEST(ConductorSpecularReflectanceTextureScalesF0) {
  One m("<bsdf type=\"conductor\">" + Str("material", "Cu") +
        "<texture name=\"specular_reflectance\" type=\"bitmap\">" + Str("filename", "r.png") +
        "</texture></bsdf>");
  CHECK(m.P().base_color.texture != nullptr);
  usd_scene_import::ComplexIor cu;
  CHECK(usd_scene_import::FindNamedMetal("Cu", &cu));
  const TextureNode& scale = *m.P().base_color.texture;
  CHECK(scale.kind == TextureNode::Kind::kBinary && scale.op == TextureNode::Op::kMultiply);
  CHECK_VEC(scale.inputs[1]->value, usd_scene_import::ConductorF0(cu));
}

// ---- principled

TEST(PrincipledMapsTheParametersThatHaveAnOpenPbrEquivalent) {
  One m("<bsdf type=\"principled\">" + Rgb("base_color", 0.8, 0.2, 0.1) + Float("metallic", 0.3) +
        Float("roughness", 0.4) + Float("specular", 0.5) + Float("spec_trans", 0.25) +
        Float("sheen", 0.6) + Float("clearcoat", 0.7) + Float("clearcoat_gloss", 1.0) +
        "</bsdf>");
  // The base is raised by what the clearcoat (weight 0.25 * 0.7, gloss 1) takes,
  // and by what the specular layer (index 1.5, alpha 0.16) takes.
  const double f = ClearcoatBaseFactor(0.175, 1.5, 0.001);
  const double fs = SpecularBaseFactor(1, 1.5, 0.16, 0.3);
  CHECK_VEC(m.P().base_color.value, (Vec3{0.8 * f * fs, 0.2 * f * fs, 0.1 * f * fs}));
  CHECK_NEAR(m.P().base_metalness.value, 0.3, kEps);
  CHECK_NEAR(m.P().specular_roughness.value, 0.4, kEps);  // alpha = roughness^2 in both
  // specular 0.5: F0 = 0.08 * 0.5 = 0.04, so the index is (1 + 0.2) / (1 - 0.2) = 1.5,
  // which the specular layer keeps under the clearcoat (OpenPBR's coat-relative eta_s).
  CHECK_NEAR(m.P().specular_ior.value, SpecularUnderCoat(1.5, 1.5, 0.175).ior, 1e-9);
  CHECK_NEAR(m.P().transmission_weight.value, 0.25, kEps);
  // Mitsuba tints each refraction by sqrt(base_color): a closed object shows base_color;
  // the coat dims each refraction by 1 - w E, which the factor restores (the
  // specular layer's factor is for the diffuse base only).
  CHECK_VEC(m.P().transmission_color.value,
            (Vec3{std::sqrt(0.8) * f, std::sqrt(0.2) * f, std::sqrt(0.1) * f}));
  CHECK_NEAR(m.P().fuzz_weight.value, 0.6, kEps);
  CHECK_NEAR(m.P().coat_weight.value, 0.25 * 0.7, kEps);
  CHECK_NEAR(m.P().coat_ior.value, 1.5, kEps);
  // The clearcoat is added on top; the base is not darkened under it.
  CHECK(m.P().coat_darkening.set);
  CHECK_NEAR(m.P().coat_darkening.value, 0, 0);
  // Gloss 1: alpha 0.001, roughness sqrt(0.001).
  CHECK_NEAR(m.P().coat_roughness.value, std::sqrt(0.001), 1e-12);
}

TEST(PrincipledClearcoatIsAQuarterWeightCoatThatLeavesTheBaseAlbedo) {
  // Mitsuba's clearcoat lobe has 0.25 of the hemispherical albedo of an IOR 1.5
  // coat and takes nothing from the base. The OpenPBR specification dims the
  // base under a coat once, by (1 - w E), so the base is divided by it.
  CHECK_NEAR(ClearcoatBaseFactor(0, 1.5, 0.01), 1, 0);
  const double e = usd_scene_import::OpenPbrCoatAlbedo(1.5, 0.1);
  CHECK_NEAR(ClearcoatBaseFactor(0.25, 1.5, 0.1), 1 / (1 - 0.25 * e), 1e-12);
  // Smooth IOR 1.5: E = 0.0918, factor 1 / (1 - 0.02295) = 1.0235.
  CHECK_NEAR(ClearcoatBaseFactor(0.25, 1.5, 0), 1.0235, 1e-3);
  // clearcoat 1, gloss 0 (alpha 0.1), specular 0 (no specular layer): a 0.5
  // base is raised; a 0.99 one is clamped to 1.
  One grey("<bsdf type=\"principled\">" + Rgb("base_color", 0.5, 0.99, 0.0) +
           Float("clearcoat", 1.0) + Float("specular", 0.0) + "</bsdf>");
  const double f = ClearcoatBaseFactor(0.25, 1.5, 0.1);
  CHECK(f > 1.015 && f < 1.03);
  CHECK_VEC(grey.P().base_color.value, (Vec3{0.5 * f, 1.0, 0.0}));
  CHECK_NEAR(grey.P().coat_weight.value, 0.25, kEps);
  // No clearcoat, specular 0: the base is kept.
  One plain("<bsdf type=\"principled\">" + Rgb("base_color", 0.5, 0.5, 0.5) +
            Float("specular", 0.0) + "</bsdf>");
  CHECK_VEC(plain.P().base_color.value, (Vec3{0.5, 0.5, 0.5}));
  CHECK(!plain.P().coat_weight.set);
}

TEST(PrincipledBaseIsRaisedByWhatTheSpecularLayerTakes) {
  // Mitsuba adds its diffuse and specular lobes; OpenPBR's specular layer passes
  // (1 - E(mu)) of the light to the base, (1 - E) averaged over the hemisphere.
  // Dividing the base by (1 - E) keeps its hemispherical albedo.
  CHECK_NEAR(SpecularBaseFactor(1, 1.0, 0.25), 1, 0);   // index 1: no layer
  CHECK_NEAR(SpecularBaseFactor(0, 1.5, 0.25), 1, 0);   // weight 0: no layer
  const double e = usd_scene_import::OpenPbrCoatAlbedo(1.5, 0.25);
  CHECK_NEAR(SpecularBaseFactor(1, 1.5, 0.25), 1 / (1 - e), 1e-12);
  CHECK_NEAR(SpecularBaseFactor(0.5, 1.5, 0.25), 1 / (1 - 0.5 * e), 1e-12);
  CHECK_NEAR(SpecularBaseFactor(1, 1 / 1.5, 0.25), SpecularBaseFactor(1, 1.5, 0.25), 1e-12);
  // specular 0.5 (index 1.5): about 9% at roughness 0.3, 4% at 0.7; it grows
  // with the index (specular 1: index 1.79).
  const double f3 = SpecularBaseFactor(1, 1.5, 0.09), f7 = SpecularBaseFactor(1, 1.5, 0.49);
  CHECK(f3 > 1.08 && f3 < 1.095);
  CHECK(f7 > 1.035 && f7 < 1.05);
  CHECK(SpecularBaseFactor(1, (1 + std::sqrt(0.08)) / (1 - std::sqrt(0.08)), 0.09) > f3);
  // Mitsuba's defaults (specular 0.5, roughness 0.5): a 0.5 base is raised; a
  // 0.95 channel is clamped to 1.
  const double fd = SpecularBaseFactor(1, 1.5, 0.25);
  One grey("<bsdf type=\"principled\">" + Rgb("base_color", 0.5, 0.95, 0.0) + "</bsdf>");
  CHECK_VEC(grey.P().base_color.value, (Vec3{0.5 * fd, 1.0, 0.0}));
  // base_color is also the metal's reflectance: with metallic m, raising the
  // base by k - 1 adds ((1 - m)(1 - E) + m)(k - 1) of it and the diffuse lacks
  // (1 - m) E. metallic 1 is not raised.
  const double ed = usd_scene_import::OpenPbrCoatAlbedo(1.5, 0.25);
  const double fm = SpecularBaseFactor(1, 1.5, 0.25, 0.5);
  CHECK_NEAR(fm, 1 + 0.5 * ed / (0.5 * (1 - ed) + 0.5), 1e-12);
  CHECK(fm > 1 && fm < fd);
  CHECK_NEAR(SpecularBaseFactor(1, 1.5, 0.25, 1), 1, 1e-12);
  One metal("<bsdf type=\"principled\">" + Rgb("base_color", 0.5, 0.5, 0.5) +
            Float("metallic", 0.5) + "</bsdf>");
  CHECK_VEC(metal.P().base_color.value, (Vec3{0.5 * fm, 0.5 * fm, 0.5 * fm}));
  // The roughness and eta set the factor.
  One rough("<bsdf type=\"principled\">" + Rgb("base_color", 0.5, 0.5, 0.5) +
            Float("roughness", 0.7) + Float("eta", 1.33) + "</bsdf>");
  const double fr = SpecularBaseFactor(1, 1.33, 0.49);
  CHECK_VEC(rough.P().base_color.value, (Vec3{0.5 * fr, 0.5 * fr, 0.5 * fr}));
  // The transmission keeps sqrt(base_color): Mitsuba weights it by 1 - F as well.
  One trans("<bsdf type=\"principled\">" + Rgb("base_color", 0.25, 0.25, 0.25) +
            Float("spec_trans", 0.5) + "</bsdf>");
  CHECK_VEC(trans.P().base_color.value, (Vec3{0.25 * fd, 0.25 * fd, 0.25 * fd}));
  CHECK_VEC(trans.P().transmission_color.value, (Vec3{0.5, 0.5, 0.5}));
  // principledthin is not raised (its diffuse goes to the thin-walled subsurface).
  One thin("<bsdf type=\"principledthin\">" + Rgb("base_color", 0.5, 0.5, 0.5) + "</bsdf>");
  CHECK_VEC(thin.P().base_color.value, (Vec3{0.5, 0.5, 0.5}));
}

TEST(PrincipledSpecularKeepsMitsubasIndexUnderTheClearcoat) {
  // OpenPBR: eta_s = mix(s, max(s / c, c / s), w); the reflectance at normal
  // incidence is specular_weight F0(eta_s). It must be Mitsuba's F0(eta).
  const auto f0 = [](double n) { return std::pow((n - 1) / (n + 1), 2); };
  const auto eta_s = [](double s, double c, double w) {
    const double r = s / c > 1 ? s / c : c / s;
    return s + (r - s) * w;
  };
  for (double w : {0.05, 0.25, 0.5, 1.0})
    for (double eta : {1.0, 1.03, 1.1, 1.2, 1.375, 1.5, 1.8, 2.5}) {
      const CoatedSpecular cs = SpecularUnderCoat(eta, 1.5, w);
      CHECK(cs.ior > 0);
      CHECK(cs.weight >= 0 && cs.weight <= 1);
      CHECK_NEAR(cs.weight * f0(eta_s(cs.ior, 1.5, w)), f0(eta), 1e-9);
    }
  // Reachable indices keep weight 1; eta 1 cannot be reached and gets weight 0.
  CHECK_NEAR(SpecularUnderCoat(1.5, 1.5, 0.25).weight, 1, 0);
  CHECK_NEAR(SpecularUnderCoat(1.0, 1.5, 0.25).weight, 0, 0);
  CHECK_NEAR(SpecularUnderCoat(1.5, 1.5, 0).ior, 1.5, 0);
  // principled specular 0 (eta 1) with a clearcoat: no specular layer.
  One none("<bsdf type=\"principled\">" + Float("specular", 0.0) + Float("clearcoat", 1.0) +
           "</bsdf>");
  CHECK(none.P().specular_weight.set);
  CHECK_NEAR(none.P().specular_weight.value, 0, 1e-12);
  // specular 0.5 (eta 1.5): eta_s of the authored index is 1.5.
  One half("<bsdf type=\"principled\">" + Float("specular", 0.5) + Float("clearcoat", 1.0) +
           "</bsdf>");
  CHECK_NEAR(eta_s(half.P().specular_ior.value, 1.5, 0.25), 1.5, 1e-9);
  // Without a clearcoat the index is Mitsuba's.
  One plain("<bsdf type=\"principled\">" + Float("specular", 0.5) + "</bsdf>");
  CHECK_NEAR(plain.P().specular_ior.value, 1.5, 1e-9);
}

TEST(PrincipledEtaReplacesSpecularAndAnisotropyKeepsTheLongAxis) {
  One eta("<bsdf type=\"principled\">" + Float("eta", 1.33) + "</bsdf>");
  CHECK_NEAR(eta.P().specular_ior.value, 1.33, kEps);
  // anisotropic 0.5: aspect = sqrt(1 - 0.45) = 0.74162; alpha = 0.5^2 = 0.25;
  // alpha_u = 0.25 / aspect, alpha_v = 0.25 * aspect, so alpha_v / alpha_u = aspect^2 = 0.55.
  One an("<bsdf type=\"principled\">" + Float("anisotropic", 0.5) + "</bsdf>");
  CHECK_NEAR(an.P().specular_roughness_anisotropy.value, 0.45, 1e-9);
  const double aspect = std::sqrt(0.55);
  const double alpha_u = 0.25 / aspect;
  const double r = an.P().specular_roughness.value;
  // OpenPBR's forward formula: alpha_x = r^2 sqrt(2 / (1 + (1 - anisotropy)^2)).
  const double alpha_x = r * r * std::sqrt(2 / (1 + 0.55 * 0.55));
  CHECK_NEAR(alpha_x, alpha_u, 1e-9);
}

TEST(PrincipledTintsAndFlatnessAreHandledOrDropped) {
  // spec_tint 1 with base (0.5, 0.25, 0.1): tint = base / luminance.
  One m("<bsdf type=\"principled\">" + Rgb("base_color", 0.5, 0.25, 0.1) + Float("spec_tint", 1.0) +
        Float("flatness", 0.5) + "</bsdf>");
  const double y = 0.2126 * 0.5 + 0.7152 * 0.25 + 0.0722 * 0.1;
  CHECK_NEAR(m.P().specular_color.value[0], 0.5 / y, 1e-3);
  CHECK(Dropped(m.problems, "flatness"));
  One clean("<bsdf type=\"principled\"/>");
  CHECK(!clean.P().specular_color.set);
  CHECK(!clean.P().coat_weight.set);
  CHECK(!clean.P().fuzz_weight.set);
  CHECK(!clean.P().transmission_weight.set);
  CHECK(!Dropped(clean.problems, "flatness"));
  // Defaults: roughness 0.5, specular 0.5 (index 1.5).
  CHECK_NEAR(clean.P().specular_roughness.value, 0.5, kEps);
  CHECK_NEAR(clean.P().specular_ior.value, 1.5, 1e-9);
}

// ---- wrappers

TEST(TwoSidedUnwrapsAndMarksTheShapeDoubleSided) {
  One m("<bsdf type=\"twosided\"><bsdf type=\"diffuse\">" + Rgb("reflectance", 0.3, 0.3, 0.3) +
        "</bsdf></bsdf>");
  CHECK(m.scene.shapes[0].double_sided);
  CHECK_VEC(m.P().base_color.value, (Vec3{0.3, 0.3, 0.3}));
  One one_sided("<bsdf type=\"diffuse\"/>");
  CHECK(!one_sided.scene.shapes[0].double_sided);
  // A different back side is not supported: the front is used for both, with a note.
  One two("<bsdf type=\"twosided\"><bsdf type=\"diffuse\">" + Rgb("reflectance", 0.1, 0.1, 0.1) +
          "</bsdf><bsdf type=\"diffuse\">" + Rgb("reflectance", 0.9, 0.9, 0.9) + "</bsdf></bsdf>");
  CHECK_VEC(two.P().base_color.value, (Vec3{0.1, 0.1, 0.1}));
  CHECK(Noted(two.problems, "back side"));
}

TEST(TwoSidedStaysDoubleSidedWhenTheInnerBsdfIsNotSupported) {
  One m("<bsdf type=\"twosided\"><bsdf type=\"hk\"/></bsdf>");
  CHECK(m.scene.shapes[0].double_sided);
  CHECK(!m.Supported());
  CHECK(Dropped(m.problems, "\"hk\""));
}

TEST(BlendBsdfIsAMixOfTwoSurfacesInDocumentOrder) {
  // Nested first, referenced second, in document order: weight 0 selects the first.
  One m("<bsdf type=\"blendbsdf\">" + Float("weight", 0.25) + "<bsdf type=\"diffuse\">" +
        Rgb("reflectance", 1, 0, 0) + "</bsdf><ref id=\"blue\"/></bsdf>",
        "3.0.0", "<bsdf type=\"diffuse\" id=\"blue\">" + Rgb("reflectance", 0, 0, 1) + "</bsdf>");
  const SurfaceSpec* t = m.Tree();
  CHECK(t && t->mix);
  if (!t || !t->mix) return;
  CHECK_NEAR(t->mix->amount.constant[0], 0.25, kEps);
  CHECK_VEC(ParamsView(t->mix->bg).base_color.value, (Vec3{1, 0, 0}));
  CHECK_VEC(ParamsView(t->mix->fg).base_color.value, (Vec3{0, 0, 1}));
  // A reference placed first comes first.
  One swapped("<bsdf type=\"blendbsdf\"><ref id=\"blue\"/><bsdf type=\"diffuse\">" +
                  Rgb("reflectance", 1, 0, 0) + "</bsdf></bsdf>",
              "3.0.0", "<bsdf type=\"diffuse\" id=\"blue\">" + Rgb("reflectance", 0, 0, 1) + "</bsdf>");
  CHECK(swapped.Tree()->mix);
  CHECK_VEC(ParamsView(swapped.Tree()->mix->bg).base_color.value, (Vec3{0, 0, 1}));
  CHECK_NEAR(swapped.Tree()->mix->amount.constant[0], 0.5, 0);  // the default weight
}

TEST(BlendBsdfWeightCanBeATextureAndAnUnsupportedSideDropsTheBlend) {
  One t("<bsdf type=\"blendbsdf\"><texture name=\"weight\" type=\"bitmap\">" +
        Str("filename", "w.png") + "<boolean name=\"raw\" value=\"true\"/></texture>"
        "<bsdf type=\"diffuse\"/><bsdf type=\"plastic\"/></bsdf>");
  CHECK(t.Tree() && t.Tree()->mix);
  CHECK(t.Tree()->mix->amount.texture != nullptr);
  One bad("<bsdf type=\"blendbsdf\"><bsdf type=\"diffuse\"/><bsdf type=\"hair\"/></bsdf>");
  CHECK(!bad.Supported());
  CHECK(Dropped(bad.problems, "blendbsdf"));
}

TEST(MaskSetsTheOpacityOfEveryLeafBelow) {
  One m("<bsdf type=\"mask\">" + Float("opacity", 0.3) + "<bsdf type=\"diffuse\"/></bsdf>");
  CHECK_NEAR(m.P().geometry_opacity.value, 0.3, kEps);
  // Over a blend: both sides get it.
  One blend("<bsdf type=\"mask\">" + Float("opacity", 0.4) +
            "<bsdf type=\"blendbsdf\"><bsdf type=\"diffuse\"/><bsdf type=\"plastic\"/></bsdf></bsdf>");
  CHECK(blend.Tree()->mix);
  CHECK_NEAR(ParamsView(blend.Tree()->mix->bg).geometry_opacity.value, 0.4, kEps);
  CHECK_NEAR(ParamsView(blend.Tree()->mix->fg).geometry_opacity.value, 0.4, kEps);
  // Over a twosided bsdf the shape is double sided too.
  One two("<bsdf type=\"mask\"><bsdf type=\"twosided\"><bsdf type=\"diffuse\"/></bsdf></bsdf>");
  CHECK(two.scene.shapes[0].double_sided);
  CHECK_NEAR(two.P().geometry_opacity.value, 0.5, 0);  // the default opacity
  // An RGB opacity is averaged.
  One rgb("<bsdf type=\"mask\">" + Rgb("opacity", 0.3, 0.6, 0.9) + "<bsdf type=\"diffuse\"/></bsdf>");
  CHECK_NEAR(rgb.P().geometry_opacity.value, 0.6, 1e-9);
}

TEST(MaskOpacityCanBeATexture) {
  One m("<bsdf type=\"mask\"><texture name=\"opacity\" type=\"bitmap\">" +
        Str("filename", "cut.png") + "<boolean name=\"raw\" value=\"true\"/></texture>"
        "<bsdf type=\"diffuse\"/></bsdf>");
  CHECK(m.P().geometry_opacity.texture != nullptr);
  CHECK(m.P().geometry_opacity.texture->image.color_space.empty());
}

TEST(AnExrTextureWithOtherChromaticitiesCarriesItsColourSpace) {
  const std::filesystem::path dir = FreshFolder("usd_mitsuba_texture_exr");
  const float rec709[8] = {0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f};
  const float rec2020[8] = {0.708f, 0.292f, 0.170f, 0.797f, 0.131f, 0.046f, 0.3127f, 0.3290f};
  const float ap0[8] = {0.7347f, 0.2653f, 0.0f, 1.0f, 0.0001f, -0.077f, 0.32168f, 0.33767f};
  WriteExrHeader(dir / "plain.exr", rec709);
  const std::uintmax_t wide_size = WriteExrHeader(dir / "wide.exr", rec2020);
  WriteExrHeader(dir / "aces.exr", ap0);
  // DWAA (8): the pixels are not decoded here, the header is still read.
  WriteExrHeader(dir / "aces_dwaa.exr", ap0, 8);
  MemoryFiles files;
  const ParseOptions options = files.Options((dir / "scene.xml").generic_string());
  auto space = [&](const char* file, const char* name, Problems* problems) {
    SceneDescription scene;
    CHECK(Read("<shape type=\"cube\"><bsdf type=\"diffuse\"><texture type=\"bitmap\" "
               "name=\"reflectance\">" + Str("filename", file) + "</texture></bsdf></shape>",
               &scene, problems, "3.0.0", options));
    (void)name;
    const SurfaceSpec& s = scene.materials.at(0).surface;
    return s.Find("base_color")->value.texture->image.color_space;
  };
  Problems problems;
  CHECK_EQ(space("plain.exr", "", &problems), std::string("lin_rec709"));
  CHECK_EQ(CountWarnings(problems), 0);
  CHECK_EQ(space("wide.exr", "", &problems), std::string("lin_rec2020"));
  CHECK(Noted(problems, "white point adaptation"));
  CHECK_EQ(space("aces.exr", "", &problems), std::string("lin_ap0"));
  CHECK_EQ(space("aces_dwaa.exr", "", &problems), std::string("lin_ap0"));
  // The file is not rewritten.
  CHECK_EQ(std::filesystem::file_size(dir / "wide.exr"), wide_size);
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(NullIsInvisible) {
  One m("<bsdf type=\"null\"/>");
  CHECK(m.Supported());
  CHECK_NEAR(m.P().geometry_opacity.value, 0, 0);
}

TEST(BumpAndNormalMapsFeedTheShadingNormal) {
  One bump("<bsdf type=\"bumpmap\"><texture type=\"bitmap\">" + Str("filename", "h.png") +
           "</texture>" + Float("scale", 0.5) + "<bsdf type=\"diffuse\"/></bsdf>");
  const TexturePtr bump_node = bump.P().geometry_normal.texture;
  CHECK(bump_node != nullptr);
  CHECK(bump_node->kind == TextureNode::Kind::kBump);
  // The cube's sides are 2 wide for one unit of st, and MaterialX's bump divides
  // the slope by 16: 0.5 * 16 / 2.
  CHECK_NEAR(bump_node->scale, 4, 1e-6);
  CHECK(bump_node->inputs[0]->kind == TextureNode::Kind::kImage);
  CHECK(bump_node->inputs[0]->channels == usd_scene_import::ImageChannels::kLuminance);
  CHECK(bump_node->inputs[0]->image.color_space == "srgb_texture");
  One normal("<bsdf type=\"normalmap\"><texture name=\"normalmap\" type=\"bitmap\">" +
             Str("filename", "n.png") + "<boolean name=\"raw\" value=\"true\"/></texture>"
             "<bsdf type=\"diffuse\"/></bsdf>");
  const TexturePtr normal_node = normal.P().geometry_normal.texture;
  CHECK(normal_node != nullptr);
  CHECK(normal_node->kind == TextureNode::Kind::kNormalMap);
  // The cube's st is right-handed: n x dp/du already is the bitangent along +t.
  CHECK(!normal_node->flip_bitangent);
  CHECK(normal_node->inputs[0]->channels == usd_scene_import::ImageChannels::kVector3);
  CHECK(normal_node->inputs[0]->image.color_space.empty());  // data
  // A normal map without its texture keeps the surface and says so.
  One missing("<bsdf type=\"normalmap\"><bsdf type=\"diffuse\"/></bsdf>");
  CHECK(missing.Supported());
  CHECK(Dropped(missing.problems, "bump or normal map"));
}

TEST(CoatingAddsACoatOverTheNestedBsdf) {
  // sigma_a (0.1, 0.2, 0.5), thickness 5: coat_color = exp(-2 * sigma * thickness)
  // = exp(-1), exp(-2), exp(-5) (OpenPBR's coat_color is the square of the
  // normal-incidence transmittance).
  One m("<bsdf type=\"coating\">" + Float("int_ior", 1.7) + Float("ext_ior", 1) + Float("thickness", 5) +
        Rgb("sigma_a", 0.1, 0.2, 0.5) + "<bsdf type=\"diffuse\"/></bsdf>");
  CHECK_NEAR(m.P().coat_weight.value, 1, 0);
  CHECK_NEAR(m.P().coat_ior.value, 1.7, kEps);
  CHECK_NEAR(m.P().coat_roughness.value, 0, 0);
  CHECK_NEAR(m.P().coat_color.value[0], std::exp(-1.0), 1e-9);
  CHECK_NEAR(m.P().coat_color.value[1], std::exp(-2.0), 1e-9);
  CHECK_NEAR(m.P().coat_color.value[2], std::exp(-5.0), 1e-9);
  // The nested bsdf is kept.
  CHECK_NEAR(m.P().specular_weight.value, 0, 0);
  One clear("<bsdf type=\"coating\"><bsdf type=\"diffuse\"/></bsdf>");
  CHECK(!clear.P().coat_color.set);
  CHECK_NEAR(clear.P().coat_ior.value, 1.5046 / 1.000277, 1e-9);
}

TEST(CoatingSolvesTheBaseForMitsubasHemisphericalAlbedo) {
  // eta 1.5: Fdr_ext = 0.0918, so 0.6's coating shows R (1 - Fdr)^2 / eta^2 =
  // 0.3666 R of the nested albedo; OpenPBR's K = 1 - (1 - 0.04) / 2.25 = 0.5733
  // and its smooth coat reflects the same 0.0918, whence the base colour.
  CHECK_NEAR(CoatingDiffuseAlbedo(1.0, 1.5, 0), 0.3666, 1e-3);
  for (double r : {0.1, 0.2, 0.5, 0.8, 1.0}) {
    const double b = CoatedBaseColorFor(r, 1.5, 0);
    CHECK(b > 0 && b <= 1);
    CHECK_NEAR(OpenPbrCoatedDiffuseAlbedo(b, 1.5, 0), CoatingDiffuseAlbedo(r, 1.5, 0), 1e-9);
  }
  // A white nested base needs a base colour of 0.61.
  CHECK_NEAR(CoatedBaseColorFor(1.0, 1.5, 0), 0.6134, 1e-3);
  // The solve is not linear: dark bases need a larger share of the nested albedo.
  CHECK(CoatedBaseColorFor(0.2, 1.5, 0) / 0.2 > CoatedBaseColorFor(0.8, 1.5, 0) / 0.8);
  // A rougher coat reflects more, so the same albedo needs a lighter base.
  CHECK(CoatedBaseColorFor(0.5, 1.5, 0.3) > CoatedBaseColorFor(0.5, 1.5, 0));
}

TEST(CoatingOverDiffuseSetsTheSolvedBaseColor) {
  const double eta = 1.5046 / 1.000277;
  One m("<bsdf type=\"coating\"><bsdf type=\"diffuse\">" + Rgb("reflectance", 0.8, 0.5, 0.2) +
        "</bsdf></bsdf>");
  CHECK_NEAR(m.P().base_color.value[0], CoatedBaseColorFor(0.8, eta, 0), 1e-9);
  CHECK_NEAR(m.P().base_color.value[1], CoatedBaseColorFor(0.5, eta, 0), 1e-9);
  CHECK_NEAR(m.P().base_color.value[2], CoatedBaseColorFor(0.2, eta, 0), 1e-9);
  CHECK(m.P().base_color.value[0] < 0.8);
  // The coat does not change a diffuse base's absent specular layer.
  CHECK(!m.P().specular_ior.set);
  // A rough coating uses its alpha (a Beckmann alpha 0.1 is a GGX alpha 0.1 / 1.1).
  One rough("<bsdf type=\"roughcoating\">" + Float("alpha", 0.1) + "<bsdf type=\"diffuse\">" +
            Rgb("reflectance", 0.8, 0.5, 0.2) + "</bsdf></bsdf>");
  CHECK_NEAR(rough.P().base_color.value[1], CoatedBaseColorFor(0.5, eta, BeckmannToGgxAlpha(0.1)), 1e-9);
  // The default nested reflectance is 0.5.
  One plain("<bsdf type=\"coating\"><bsdf type=\"diffuse\"/></bsdf>");
  CHECK_NEAR(plain.P().base_color.value[0], CoatedBaseColorFor(0.5, eta, 0), 1e-9);
}

TEST(CoatingOverASpecularBaseUsesTheRoughnessBlendedDarkening) {
  // r_b = lerp(1, r, clamp(specular_weight F0(eta_s))), eta_s relative to the coat.
  CHECK_NEAR(CoatDarkeningBaseRoughness(0, 2.25, 1.5, 0), 1, 0);  // no specular layer
  const double f0 = std::pow(0.5 / 2.5, 2);                      // eta_s 1.5
  CHECK_NEAR(CoatDarkeningBaseRoughness(1, 2.25, 1.5, 0), 1 - f0, 1e-12);
  CHECK_NEAR(CoatDarkeningBaseRoughness(1, 2.25, 1.5, 0.5), 1 - 0.5 * f0, 1e-12);
  // A specular index below the coat's is inverted (OpenPBR's total internal reflection fix).
  CHECK_NEAR(CoatDarkeningBaseRoughness(1, 1.0, 1.5, 0), 1 - f0, 1e-12);
  // r_b 1 is the closed form; a lower r_b lowers K, so the albedo rises.
  const double closed = OpenPbrCoatedDiffuseAlbedo(0.5, 1.5, 0);
  CHECK_NEAR(OpenPbrCoatedDiffuseAlbedo(0.5, 1.5, 0, 1), closed, 0);
  const double blended = OpenPbrCoatedDiffuseAlbedo(0.5, 1.5, 0, 1 - f0);
  CHECK(blended > closed * 1.01 && blended < closed * 1.06);
  // The solve inverts the blended albedo: a lighter base needs less base colour.
  for (double r : {0.2, 0.5, 0.8}) {
    const double b = CoatedBaseColorFor(r, 1.5, 0, 1 - f0);
    CHECK_NEAR(OpenPbrCoatedDiffuseAlbedo(b, 1.5, 0, 1 - f0), CoatingDiffuseAlbedo(r, 1.5, 0), 1e-9);
    CHECK(b < CoatedBaseColorFor(r, 1.5, 0));
  }
  // A coating over a plastic solves its base colour with the plastic's r_b; over
  // a diffuse (no specular layer) it keeps the closed form.
  const double eta = 1.5046 / 1.000277;
  One plastic("<bsdf type=\"coating\"><bsdf type=\"plastic\">" +
              Rgb("diffuse_reflectance", 0.5, 0.5, 0.5) + "</bsdf></bsdf>");
  One alone("<bsdf type=\"plastic\">" + Rgb("diffuse_reflectance", 0.5, 0.5, 0.5) + "</bsdf>");
  const double rb = CoatDarkeningBaseRoughness(1, plastic.P().specular_ior.value, eta,
                                               plastic.P().specular_roughness.value);
  CHECK(rb < 1);
  CHECK_NEAR(plastic.P().base_color.value[0],
             CoatedBaseColorFor(alone.P().base_color.value[0], eta, 0, rb), 1e-9);
  One diffuse("<bsdf type=\"coating\"><bsdf type=\"diffuse\">" + Rgb("reflectance", 0.5, 0.5, 0.5) +
              "</bsdf></bsdf>");
  CHECK_NEAR(diffuse.P().base_color.value[0], CoatedBaseColorFor(0.5, eta, 0), 1e-9);
}

TEST(CoatingOverATexturedBaseScalesTheTexture) {
  One m("<bsdf type=\"coating\"><bsdf type=\"diffuse\"><texture type=\"checkerboard\" "
        "name=\"reflectance\"/></bsdf></bsdf>");
  CHECK(m.P().base_color.texture != nullptr);
  CHECK(Noted(m.problems, "textured base colour"));
}

TEST(CoatingKeepsMetalsAndGivesThePlasticBaseARelativeIndex) {
  One metal("<bsdf type=\"coating\"><bsdf type=\"conductor\"/></bsdf>");
  CHECK_NEAR(metal.P().base_metalness.value, 1, 0);
  One plastic("<bsdf type=\"coating\">" + Float("int_ior", 1.5) + Float("ext_ior", 1) +
              "<bsdf type=\"plastic\">" + Float("int_ior", 1.4) + Float("ext_ior", 1) +
              "</bsdf></bsdf>");
  // 0.6 evaluates the plastic against air; OpenPBR divides the base index by the coat's.
  CHECK_NEAR(plastic.P().specular_ior.value, 1.4 * 1.5, 1e-9);
  CHECK_NEAR(plastic.P().coat_ior.value, 1.5, 1e-9);
}

TEST(RoughCoatingUsesAlphaAsCoatRoughness) {
  One m("<bsdf type=\"roughcoating\">" + Str("distribution", "ggx") + Float("alpha", 0.04) +
        "<bsdf type=\"diffuse\"/></bsdf>");
  CHECK_NEAR(m.P().coat_roughness.value, 0.2, 1e-12);
}

TEST(CoatingOverARefersToTheSharedConductor) {
  // The test ball: a coating whose nested bsdf is a <ref> to a conductor.
  One m("<bsdf type=\"twosided\" id=\"outer\"><bsdf type=\"coating\"><ref id=\"metal\"/></bsdf></bsdf>",
        "3.0.0", "<bsdf type=\"roughconductor\" id=\"metal\">" + Str("material", "Cu") + "</bsdf>");
  CHECK(m.Supported());
  CHECK_NEAR(m.P().base_metalness.value, 1, 0);
  CHECK_NEAR(m.P().coat_weight.value, 1, 0);
  CHECK(m.scene.shapes[0].double_sided);
}

// ---- measured bsdfs

namespace {

// An RGL tabulated BSDF file (a Mitsuba tensor file) with two wavelengths,
// three incident elevations whose reflectance grids average `albedo[t]`, and an
// isotropic NDF of GGX width `alpha` (0: a constant distribution).
std::string TensorFile(const std::vector<double>& albedo, double alpha) {
  struct F {
    std::string name;
    std::vector<uint64_t> shape;
    std::vector<float> values;
  };
  const double pi = 3.14159265358979323846;
  std::vector<F> fields;
  fields.push_back({"theta_i", {3}, {0.0f, 1.2f, 1.5707964f}});
  fields.push_back({"wavelengths", {2}, {360.0f, 830.0f}});
  F spectra{"spectra", {1, 3, 2, 4, 4}, {}};
  for (size_t t = 0; t < 3; ++t)
    for (size_t i = 0; i < 2 * 16; ++i)
      spectra.values.push_back(static_cast<float>(albedo[t] * (i % 2 ? 1.5 : 0.5)));
  fields.push_back(spectra);
  F ndf{"ndf", {2, 64}, {}};
  for (size_t r = 0; r < 2; ++r)
    for (size_t i = 0; i < 64; ++i) {
      const double u = i / 63.0, th = std::min(u * u * pi / 2, 1.5);
      double d = 1 / pi;
      if (alpha > 0) {
        const double c = std::cos(th), t2 = std::tan(th) * std::tan(th);
        d = alpha * alpha / (pi * std::pow(c, 4) * std::pow(alpha * alpha + t2, 2));
      }
      ndf.values.push_back(static_cast<float>(d * 3));
    }
  fields.push_back(ndf);
  auto le = [](std::string* s, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) s->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
  };
  std::string header("tensor_file", 11);
  header.push_back('\0');
  header += std::string("\x01\x00", 2);
  le(&header, fields.size(), 4);
  size_t header_size = header.size();
  for (const F& f : fields) header_size += 2 + f.name.size() + 2 + 1 + 8 + 8 * f.shape.size();
  std::string data;
  for (const F& f : fields) {
    le(&header, f.name.size(), 2);
    header += f.name;
    le(&header, f.shape.size(), 2);
    header.push_back(10);  // float32
    le(&header, header_size + data.size(), 8);
    for (uint64_t s : f.shape) le(&header, s, 8);
    for (float v : f.values) {
      uint32_t bits;
      std::memcpy(&bits, &v, 4);
      le(&data, bits, 4);
    }
  }
  return header + data;
}

// A measured bsdf naming `file` (written in a fresh folder with `bytes`).
std::string MeasuredBsdf(const std::string& folder, const std::string& bytes) {
  const std::filesystem::path dir = FreshFolder(folder);
  const std::filesystem::path file = dir / "m.bsdf";
  std::ofstream(file, std::ios::binary) << bytes;
  return "<bsdf type=\"measured\">" + Str("filename", file.generic_u8string()) + "</bsdf>";
}

}  // namespace

TEST(AMeasuredBsdfWithAWideDistributionIsDiffuse) {
  One m(MeasuredBsdf("usd_mitsuba_measured_diffuse", TensorFile({0.6, 0.65, 0.3}, 0)));
  CHECK(m.Supported());
  CHECK_NEAR(m.P().base_color.value[1], 0.6, 1e-3);
  CHECK_NEAR(m.P().specular_weight.value, 0, 0);
  CHECK(!m.P().base_metalness.set);
  CHECK(Noted(m.problems, "measured"));
}

TEST(AGlossyMeasuredBsdfIsAMetalOrADielectricByItsGrazingTrend) {
  One metal(MeasuredBsdf("usd_mitsuba_measured_metal", TensorFile({0.7, 0.6, 0.1}, 0.05)));
  CHECK(metal.Supported());
  CHECK_NEAR(metal.P().base_metalness.value, 1, 0);
  CHECK_NEAR(metal.P().base_color.value[0], 0.7, 1e-3);
  CHECK_NEAR(metal.P().specular_roughness.value, std::sqrt(0.05), 0.01);
  One plastic(MeasuredBsdf("usd_mitsuba_measured_dielectric", TensorFile({0.3, 0.5, 0.1}, 0.1)));
  CHECK(plastic.Supported());
  CHECK(!plastic.P().base_metalness.set);
  CHECK_NEAR(plastic.P().base_color.value[0], (0.3 - 0.04) / 0.96, 1e-3);
  CHECK_NEAR(plastic.P().specular_roughness.value, std::sqrt(0.1), 0.01);
}

TEST(MeasuredBsdfFilesThatCannotBeUsedGiveTheDefaultMaterial) {
  One garbage(MeasuredBsdf("usd_mitsuba_measured_garbage", "not a tensor"));
  CHECK(!garbage.Supported());
  CHECK(Dropped(garbage.problems, "not a tensor file"));
  One missing("<bsdf type=\"measured\">" + Str("filename", "no_such_file.bsdf") + "</bsdf>");
  CHECK(!missing.Supported());
  CHECK(Dropped(missing.problems, "not found"));
  One polarized("<bsdf type=\"measured_polarized\">" + Str("filename", "p.pbsdf") + "</bsdf>");
  CHECK(!polarized.Supported());
  CHECK(Dropped(polarized.problems, "polarimetric"));
}

// ---- unsupported bsdfs and sharing

TEST(UnsupportedBsdfsAreDroppedAndTheShapeUsesTheDefaultMaterial) {
  for (const char* type : {"hk", "difftrans", "hair", "measured", "polarizer"}) {
    One m(std::string("<bsdf type=\"") + type + "\"/>");
    CHECK(!m.Supported());
    CHECK_EQ(m.scene.shapes[0].material, -1);
    CHECK(Dropped(m.problems, std::string("\"") + type + "\""));
  }
  // A type that Mitsuba does not define is not quoted.
  One unknown("<bsdf type=\"zzz_secret\"/>");
  CHECK(!unknown.Supported());
  CHECK(Dropped(unknown.problems, "unrecognised type"));
  CHECK(!MessageContains(unknown.problems, "zzz_secret"));
}

TEST(ABsdfSharedByReferenceIsOneMaterialAndInlineOnesAreOwnMaterials) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<bsdf type=\"diffuse\" id=\"Wall\"/>"
             "<shape type=\"cube\"><ref id=\"Wall\"/></shape>"
             "<shape type=\"sphere\"><ref id=\"Wall\"/></shape>"
             "<shape type=\"cube\"><bsdf type=\"diffuse\"/></shape>"
             "<shape type=\"cube\"><bsdf type=\"plastic\"/></shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 4u);
  CHECK_EQ(scene.materials.size(), 3u);
  CHECK_EQ(scene.shapes[0].material, scene.shapes[1].material);
  CHECK(scene.shapes[2].material != scene.shapes[0].material);
  CHECK(scene.shapes[3].material != scene.shapes[2].material);
  CHECK_EQ(scene.materials[0].name, std::string("Wall"));
  CHECK_EQ(scene.materials[1].name, std::string("diffuse_0"));
  CHECK_EQ(scene.materials[2].name, std::string("plastic_0"));
}

TEST(AnIdRefersToTheSameBsdfWhateverTheDocumentOrder) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"cube\"><ref id=\"Later\"/></shape>"
             "<bsdf type=\"diffuse\" id=\"Later\">" + Rgb("reflectance", 0.9, 0.9, 0.9) + "</bsdf>",
             &scene, &problems));
  CHECK_EQ(scene.materials.size(), 1u);
  CHECK_EQ(scene.shapes[0].material, 0);
}

TEST(ABsdfThatRefersToItselfIsDroppedNotLooped) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<bsdf type=\"twosided\" id=\"loop\"><ref id=\"loop\"/></bsdf>"
             "<shape type=\"cube\"><ref id=\"loop\"/></shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes[0].material, -1);
  CHECK(Dropped(problems, "refer to themselves"));
}

TEST(AnAreaEmitterShapeKeepsItsBsdf) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"rectangle\"><bsdf type=\"diffuse\">" + Rgb("reflectance", 0.3, 0.3, 0.3) +
             "</bsdf><emitter type=\"area\">" + Rgb("radiance", 4, 4, 4) + "</emitter></shape>",
             &scene, &problems));
  CHECK(scene.shapes[0].emissive);
  CHECK_EQ(scene.shapes[0].material, 0);
  const auto with = WithEmission(scene.materials[0].surface, 4.0, {1, 1, 1});
  CHECK_NEAR(ParamsView(with).emission_luminance.value, 4.0, 0);
  CHECK_VEC(ParamsView(with).base_color.value, (Vec3{0.3, 0.3, 0.3}));  // still reflects
  // The original is not changed.
  CHECK(!ParamsView(scene.materials[0].surface).emission_luminance.set);
}

TEST(WithATexturedEmissionTheTextureIsTheRadiance) {
  SurfaceSpec spec;
  spec.SetColor("base_color", {0.3, 0.3, 0.3});
  const TexturePtr tex =
      usd_scene_import::PrimvarTexture("vertex_color", usd_scene_import::ValueType::kColor);
  const SurfaceSpec out = WithEmission(spec, tex);
  CHECK_NEAR(ParamsView(out).emission_luminance.value, 1.0, 0);
  CHECK(ColorOf(out, "emission_color").texture == tex);
  CHECK_VEC(ParamsView(out).base_color.value, (Vec3{0.3, 0.3, 0.3}));  // still reflects
}

TEST(WithEmissionReachesBothSidesOfAMix) {
  auto mix = std::make_shared<usd_scene_import::SurfaceMix>();
  SurfaceSpec spec;
  spec.mix = mix;
  const SurfaceSpec out = WithEmission(spec, 2.0, {1, 0.5, 0.25});
  CHECK(out.mix);
  CHECK_NEAR(ParamsView(out.mix->bg).emission_luminance.value, 2.0, 0);
  CHECK_NEAR(ParamsView(out.mix->fg).emission_luminance.value, 2.0, 0);
  CHECK(!ParamsView(mix->bg).emission_luminance.set);  // the original mix is not changed
}

TEST(UnusedBsdfPropertiesAreCountedNotQuoted) {
  One m("<bsdf type=\"diffuse\"><float name=\"zzz\" value=\"1\"/><float name=\"yyy\" value=\"2\"/></bsdf>");
  CHECK(m.Supported());
  CHECK(Dropped(m.problems, "2 properties"));
  CHECK(!MessageContains(m.problems, "zzz"));
}

// ---- textures

namespace {
const TextureNode* ColorTexture(const One& m) {
  return m.P().base_color.texture.get();
}
}  // namespace

TEST(BitmapDefaultsAreSrgbRepeatAndBilinear) {
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
        Str("filename", "textures/a.png") + "</texture></bsdf>");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  CHECK(t->kind == TextureNode::Kind::kImage);
  CHECK(t->channels == usd_scene_import::ImageChannels::kColor);
  CHECK_EQ(t->image.file, std::string("textures/a.png"));
  CHECK_EQ(t->image.color_space, std::string("srgb_texture"));
  CHECK_EQ(t->image.wrap_u, std::string("periodic"));
  CHECK_EQ(t->image.wrap_v, std::string("periodic"));
  CHECK(!t->image.closest);
  CHECK(usd_scene_import::IsIdentity(t->image.uv));  // F . identity . F
}

TEST(BitmapRawHdrWrapModeAndFilter) {
  One raw("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
          Str("filename", "a.png") + "<boolean name=\"raw\" value=\"true\"/></texture></bsdf>");
  CHECK_EQ(ColorTexture(raw)->image.color_space, std::string(""));  // data
  One exr("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
          Str("filename", "a.exr") + "</texture></bsdf>");
  CHECK_EQ(ColorTexture(exr)->image.color_space, std::string("lin_rec709"));
  One jpg("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
          Str("filename", "a.JPG") + "</texture></bsdf>");
  CHECK_EQ(ColorTexture(jpg)->image.color_space, std::string("srgb_texture"));
  One wrap("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
           Str("filename", "a.png") + Str("wrap_mode", "mirror") + Str("filter_type", "nearest") +
           "</texture></bsdf>");
  CHECK_EQ(ColorTexture(wrap)->image.wrap_u, std::string("mirror"));
  CHECK_EQ(ColorTexture(wrap)->image.wrap_v, std::string("mirror"));
  CHECK(ColorTexture(wrap)->image.closest);
  One clamp("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
            Str("filename", "a.png") + Str("wrap_mode", "clamp") + "</texture></bsdf>");
  CHECK_EQ(ColorTexture(clamp)->image.wrap_u, std::string("clamp"));
}

TEST(Old06WrapModesAndGammaAreRead) {
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
        Str("filename", "a.png") + Str("wrapModeU", "clamp") + Str("wrapModeV", "mirror") +
        Float("gamma", 2.2) + "</texture></bsdf>", "0.6.0");
  CHECK_EQ(ColorTexture(m)->image.wrap_u, std::string("clamp"));
  CHECK_EQ(ColorTexture(m)->image.wrap_v, std::string("mirror"));
  CHECK(Noted(m.problems, "gamma"));
}

TEST(BitmapToUvIsAppliedInMitsubaCoordinatesAndFlippedToMaterialXRows) {
  // Ported: to_uv = scale(2, 4) then translate(0.5, 0.25) of the Mitsuba uv
  // (v = 0 at the top row); the authored uv has v = 0 at the bottom.
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
        Str("filename", "a.png") +
        "<transform name=\"to_uv\"><scale x=\"2\" y=\"4\"/><translate x=\"0.5\" y=\"0.25\"/>"
        "</transform></texture></bsdf>");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  const double points[3][2] = {{0, 0}, {0.3, 0.8}, {1, 1}};
  for (const auto& p : points) {
    // Mitsuba: (u, 1 - v) -> (2u + 0.5, 4(1 - v) + 0.25); MaterialX row: 1 - that.
    const double mu = 2 * p[0] + 0.5, mv = 4 * (1 - p[1]) + 0.25;
    double a, b;
    Map(t->image.uv, p[0], p[1], &a, &b);
    CHECK_NEAR(a, mu, 1e-12);
    CHECK_NEAR(b, 1 - mv, 1e-12);
  }
}

TEST(ToUvMatrixOfNineNumbersHasItsTranslationInTheLastColumn) {
  // [[2 0 0.5] [0 3 0.25] [0 0 1]]: u' = 2u + 0.5, v' = 3v + 0.25.
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
        Str("filename", "a.png") +
        "<transform name=\"to_uv\"><matrix value=\"2 0 0.5 0 3 0.25 0 0 1\"/></transform>"
        "</texture></bsdf>");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  double a, b;
  Map(t->image.uv, 0.25, 0.75, &a, &b);
  // Mitsuba uv = (0.25, 0.25) -> (1.0, 1.0); MaterialX row 1 - 1.0 = 0.
  CHECK_NEAR(a, 1.0, 1e-12);
  CHECK_NEAR(b, 0.0, 1e-12);
}

TEST(OldUvOffsetAndScaleBecomeToUv) {
  // Ported: uscale 4, voffset 0.5 -> to_uv = scale(4, 1) * translate(0, 0.5).
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\">" +
        Str("filename", "a.png") + Float("uscale", 4) + Float("voffset", 0.5) + "</texture></bsdf>",
        "0.6.0");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  double a, b;
  Map(t->image.uv, 0.2, 0.3, &a, &b);
  CHECK_NEAR(a, 4 * 0.2, 1e-12);
  CHECK_NEAR(b, 1 - ((1 - 0.3) + 0.5), 1e-12);
}

TEST(CheckerboardPicksColor0OnEvenCellsOfFloorTwoUv) {
  // Ported: Mitsuba picks color0 where fract(u) > 0.5 equals fract(v) > 0.5, v being
  // Mitsuba's (top row 0). The authored map must make floor(a) + floor(b) even there.
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"checkerboard\">" +
        Rgb("color0", 1, 0, 0) + Float("color1", 0.5) + "</texture></bsdf>");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  CHECK(t->kind == TextureNode::Kind::kChecker);
  CHECK_VEC(t->inputs[0]->value, (Vec3{1, 0, 0}));  // even cells
  CHECK_VEC(t->inputs[1]->value, (Vec3{0.5, 0.5, 0.5}));  // odd cells
  const double points[5][2] = {{0.1, 0.1}, {0.6, 0.1}, {0.1, 0.6}, {0.7, 0.9}, {1.3, 0.45}};
  for (const auto& p : points) {
    const double vm = 1 - p[1];
    const bool u_hi = p[0] - std::floor(p[0]) > 0.5, v_hi = vm - std::floor(vm) > 0.5;
    double a, b;
    Map(t->uv, p[0], p[1], &a, &b);
    const bool even = (static_cast<long>(std::floor(a)) + static_cast<long>(std::floor(b))) % 2 == 0;
    CHECK_EQ(even, u_hi == v_hi);
  }
}

TEST(CheckerboardDefaultsAndToUv) {
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"checkerboard\">"
        "<transform name=\"to_uv\"><scale x=\"10\" y=\"10\"/></transform></texture></bsdf>");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  CHECK_VEC(t->inputs[0]->value, (Vec3{0.4, 0.4, 0.4}));  // Mitsuba's defaults
  CHECK_VEC(t->inputs[1]->value, (Vec3{0.2, 0.2, 0.2}));
  // Cells of 2 * 10 * uv in Mitsuba's coordinates: the u scale is 20.
  CHECK_NEAR(t->uv.a, 20, 1e-12);
  CHECK_NEAR(t->uv.d, -20, 1e-12);  // v flips
  CHECK_NEAR(t->uv.f, 20, 1e-12);
}

TEST(ATextureCanBeSharedByReference) {
  One m("<bsdf type=\"diffuse\"><ref name=\"reflectance\" id=\"tex\"/></bsdf>", "3.0.0",
        "<texture type=\"bitmap\" id=\"tex\">" + Str("filename", "shared.png") + "</texture>");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (t) CHECK_EQ(t->image.file, std::string("shared.png"));
}

TEST(ScaleTextureMultipliesTheNestedTexture) {
  One m("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"scale\">" + Float("scale", 0.5) +
        "<texture type=\"bitmap\">" + Str("filename", "a.png") + "</texture></texture></bsdf>",
        "0.6.0");
  const TextureNode* t = ColorTexture(m);
  CHECK(t != nullptr);
  if (!t) return;
  CHECK(t->kind == TextureNode::Kind::kBinary && t->op == TextureNode::Op::kMultiply);
  CHECK_VEC(t->inputs[1]->value, (Vec3{0.5, 0.5, 0.5}));
  CHECK(t->inputs[0]->kind == TextureNode::Kind::kImage);
}

TEST(UnsupportedTexturesAreDroppedAndTheParameterKeepsItsDefault) {
  One vol("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"volume\"/></bsdf>");
  CHECK(Dropped(vol.problems, "\"volume\""));
  CHECK(vol.Supported());
  CHECK_VEC(vol.P().base_color.value, (Vec3{0.5, 0.5, 0.5}));
  One odd("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"zzz_secret\"/></bsdf>");
  CHECK(Dropped(odd.problems, "unrecognised type"));
  CHECK(!MessageContains(odd.problems, "zzz_secret"));
  One none("<bsdf type=\"diffuse\"><texture name=\"reflectance\" type=\"bitmap\"/></bsdf>");
  CHECK(Dropped(none.problems, "without a filename"));
}

TEST(TexturesOnTheListedParametersAreRead) {
  const std::string tex = "type=\"bitmap\">" + Str("filename", "r.png") +
                          "<boolean name=\"raw\" value=\"true\"/></texture>";
  One diffuse("<bsdf type=\"diffuse\"><texture name=\"reflectance\" " + tex + "</bsdf>");
  CHECK(diffuse.P().base_color.texture != nullptr);
  One plastic("<bsdf type=\"plastic\"><texture name=\"diffuse_reflectance\" " + tex + "</bsdf>");
  CHECK(plastic.P().base_color.texture != nullptr);
  CHECK(plastic.P().base_color.texture->kind == TextureNode::Kind::kBinary);  // albedo match factor
  One principled("<bsdf type=\"principled\"><texture name=\"base_color\" " + tex +
                 "<texture name=\"roughness\" " + tex + "<texture name=\"metallic\" " + tex +
                 "</bsdf>");
  CHECK(principled.P().base_color.texture != nullptr);
  CHECK(principled.P().specular_roughness.texture != nullptr);
  CHECK(principled.P().base_metalness.texture != nullptr);
  One glass("<bsdf type=\"roughdielectric\"><texture name=\"specular_transmittance\" " + tex +
            "</bsdf>");
  CHECK(glass.P().transmission_color.texture != nullptr);
}

TEST(TextureFilesAreRelativeToTheRootFileOrToTheIncludingFolder) {
  MemoryFiles fs;
  fs.files["d/parts/inc.xml"] =
      "<scene version=\"3.0.0\"><bsdf type=\"diffuse\" id=\"inc\"><texture name=\"reflectance\" "
      "type=\"bitmap\"><string name=\"filename\" value=\"t/a.png\"/></texture></bsdf></scene>";
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<include filename=\"parts/inc.xml\"/><shape type=\"cube\"><ref id=\"inc\"/></shape>",
             &scene, &problems, "3.0.0", fs.Options()));
  CHECK_EQ(scene.materials.size(), 1u);
  if (scene.materials.empty()) return;
  // Relative to the root folder, as the envmap path is.
  CHECK_EQ(ParamsView(scene.materials[0].surface).base_color.texture->image.file,
           std::string("parts/t/a.png"));
}

// ---- interior media, principledthin, phong and ward, mesh_attribute

namespace {

double FloatOf(const One& m, const char* name) {
  const SurfaceSpec* t = m.Tree();
  const usd_scene_import::SurfaceInput* in = t ? t->Find(name) : nullptr;
  return in ? in->value.constant[0] : -1;
}

}  // namespace

TEST(AHomogeneousInteriorOfADielectricIsATransmissionVolume) {
  One m("<bsdf type=\"dielectric\"/><medium type=\"homogeneous\" name=\"interior\">"
        "<float name=\"sigma_t\" value=\"4\"/><float name=\"albedo\" value=\"0.5\"/>"
        "<phase type=\"hg\"/></medium>");
  CHECK(m.Supported());
  CHECK_NEAR(FloatOf(m, "transmission_depth"), 0.25, kEps);
  CHECK_NEAR(FloatOf(m, "transmission_color"), std::exp(-1.0), 1e-12);
  CHECK_NEAR(FloatOf(m, "transmission_scatter"), 0.5, 1e-12);
  CHECK_NEAR(FloatOf(m, "transmission_scatter_anisotropy"), 0.8, kEps);  // hg's default g
  CHECK_EQ(m.scene.materials.at(0).name, std::string("dielectric_0_interior"));
  // Not a dielectric: the medium is dropped, the bsdf kept.
  One diffuse("<bsdf type=\"diffuse\"/><medium type=\"homogeneous\" name=\"interior\"/>");
  CHECK(diffuse.Supported());
  CHECK_NEAR(FloatOf(diffuse, "transmission_depth"), -1, 0);
  CHECK(Dropped(diffuse.problems, "only inside a dielectric"));
}

TEST(PrincipledThinIsThinWalledWithoutMetallic) {
  One m("<bsdf type=\"principledthin\"><float name=\"diff_trans\" value=\"0.5\"/>"
        "<float name=\"metallic\" value=\"1\"/></bsdf>");
  CHECK(m.Supported());
  CHECK_NEAR(FloatOf(m, "geometry_thin_walled"), 1, 0);
  CHECK_NEAR(FloatOf(m, "subsurface_scatter_anisotropy"), -0.5, kEps);
  CHECK_NEAR(FloatOf(m, "base_metalness"), -1, 0);
  CHECK(Dropped(m.problems, "1 property"));
}

TEST(PhongAndWardAreApproximatedWithOneNotePerType) {
  One phong("<bsdf type=\"blendbsdf\"><bsdf type=\"phong\"><float name=\"exponent\" "
            "value=\"0\"/></bsdf><bsdf type=\"phong\"/></bsdf>");
  CHECK(phong.Supported());
  size_t notes = 0;
  for (const auto& p : phong.problems)
    notes += p.message.find("\"phong\" bsdf is approximated") != std::string::npos;
  CHECK_EQ(notes, size_t(1));
  // Exponent 0 is a Beckmann alpha of 1, and the GGX alpha of a Phong lobe is
  // that over 1.8 (the lobe fit, not the Beckmann-to-GGX factor).
  const SurfaceSpec& bg = phong.Tree()->mix->bg;
  CHECK_NEAR(bg.Find("specular_roughness")->value.constant[0], std::sqrt(1.0 / 1.8), 1e-9);
  // Ward's alpha is a Beckmann alpha and keeps the Beckmann-to-GGX step.
  One ward_alpha("<bsdf type=\"ward\">" + Float("alpha", 0.2) + "</bsdf>");
  CHECK_NEAR(FloatOf(ward_alpha, "specular_roughness"),
             std::sqrt(BeckmannToGgxAlpha(0.2)), 1e-9);
  One ward("<bsdf type=\"ward\"><rgb name=\"specular_reflectance\" value=\"0\"/></bsdf>");
  CHECK_NEAR(FloatOf(ward, "specular_weight"), 0, 0);
}

int main() { return RUN_ALL_TESTS(); }
