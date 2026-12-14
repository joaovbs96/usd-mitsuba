// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Mitsuba bsdfs and textures to OpenPBR surfaces. No OpenUSD here.
//
// Documentation used (Mitsuba 3):
//   bsdfs     https://mitsuba.readthedocs.io/en/stable/src/generated/plugins_bsdfs.html
//   textures  https://mitsuba.readthedocs.io/en/stable/src/generated/plugins_textures.html
// The 0.5 and 0.6 names reach this code already upgraded to the 3.0 names
// (`int_ior`, `specular_reflectance`, `diffuse_reflectance`, `to_uv`).
//
// Conventions:
//   - A microfacet `alpha` is OpenPBR's roughness squared: roughness = sqrt(alpha).
//     Beckmann and GGX are both rendered as OpenPBR's GGX (a note is recorded).
//   - A relative index of refraction eta = int_ior / ext_ior goes to `specular_ior`.
//   - Colours are linear Rec. 709; 8-bit images are tagged sRGB, `raw` ones are data.
//   - Texture coordinates: the authored `st` has v = 0 at the bottom of an image,
//     Mitsuba's v = 0 is the top row, so a bitmap is looked up with F . to_uv . F
//     (F flips v) and a checkerboard with 2 . to_uv . F.

#ifndef USD_MITSUBA_MATERIALS_H
#define USD_MITSUBA_MATERIALS_H

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mitsuba/emitters.h"
#include "mitsuba/scene.h"
#include "mitsuba/shapes.h"
#include "mitsuba/tree.h"
#include "usd_scene_import/io/medium.h"
#include "usd_scene_import/io/problems.h"
#include "usd_scene_import/io/surface_spec.h"

namespace usd_mitsuba {

// The GGX alpha that stands for a Beckmann alpha (also Ward's and Phong's):
// alpha_ggx = alpha_beckmann / 1.1. The factor minimises the error of the
// cosine-weighted lobe over incidence angles and roughness values; the longer
// tail of GGX leaves a residual that no factor removes.
constexpr double kBeckmannToGgx = 1.0 / 1.1;
inline double BeckmannToGgxAlpha(double alpha_beckmann) { return alpha_beckmann * kBeckmannToGgx; }

// MaterialX's bump node tilts the normal by scale / 16 per unit slope of the
// height in st (the Sobel factor of its heighttonormal), in unit tangents.
constexpr double kBumpSlopeToScale = 16.0;

// Two lengths of the surface per unit of st within this ratio count as equal
// when materials are shared and when a bump map gets one strength.
constexpr double kStretchTolerance = 1.05;

// A named index of refraction ("bk7", "water", ...). False for other names.
bool NamedIor(std::string_view name, double* ior);

// OpenPBR's `specular_ior` for a Mitsuba dielectric. Mitsuba only uses the
// ratio int_ior / ext_ior at the surface; OpenPBR and MaterialX take a
// material's own index, and renderers that track nested dielectrics divide it
// by the index of the enclosing material. Indices up to kAmbientIorMax
// (vacuum, air and the other gases) count as the ambient medium.
constexpr double kAmbientIorMax = 1.001;
struct DielectricIndex {
  enum class Kind {
    kAmbient,   // ext_ior is the ambient: int_ior / ext_ior
    kEmbedded,  // ext_ior names a denser enclosing medium: int_ior itself
    kBubble,    // int_ior / ext_ior < 1 against the ambient: the ratio of an
                // ambient-filled bubble to an enclosing medium of index 1 / ratio
  };
  Kind kind = Kind::kAmbient;
  double specular_ior = 1;
  double enclosing = 1;  // the index the dielectric expects around it
};
DielectricIndex DielectricInteriorIndex(double int_ior, double ext_ior);

// A float property as read from a bsdf: a constant or a texture graph (which
// wins when set).
struct FloatInput {
  bool set = false;
  double value = 0;
  usd_scene_import::TexturePtr texture;
  FloatInput& operator=(double v) {
    set = true;
    value = v;
    texture = nullptr;
    return *this;
  }
  void SetTexture(usd_scene_import::TexturePtr t) {
    set = true;
    texture = std::move(t);
  }
  bool IsConstant() const { return set && !texture; }
};

// A colour property as read from a bsdf: a constant (linear Rec. 709) or a
// texture graph.
struct ColorInput {
  bool set = false;
  usd_scene_import::Vec3 value{0, 0, 0};
  usd_scene_import::TexturePtr texture;
  ColorInput& operator=(const usd_scene_import::Vec3& v) {
    set = true;
    value = v;
    texture = nullptr;
    return *this;
  }
  void SetTexture(usd_scene_import::TexturePtr t) {
    set = true;
    texture = std::move(t);
  }
  bool IsConstant() const { return set && !texture; }
};

// The grey diffuse surface used for shapes without a bsdf and for bsdfs that
// are not supported (reflectance 0.5, no specular layer).
usd_scene_import::SurfaceSpec DefaultSurface();

// A copy of `surface` with emission on every open_pbr_surface: `luminance`
// (nits) times `color`.
usd_scene_import::SurfaceSpec WithEmission(const usd_scene_import::SurfaceSpec& surface,
                                           double luminance, const usd_scene_import::Vec3& color);

// A copy of `surface` with emission on every open_pbr_surface whose radiance
// is the colour texture `radiance` (emission_luminance 1).
usd_scene_import::SurfaceSpec WithEmission(const usd_scene_import::SurfaceSpec& surface,
                                           const usd_scene_import::TexturePtr& radiance);

// Whether a texture graph reads texture coordinates: an image, or a checker
// over uv.
bool TextureUsesTexcoords(const usd_scene_import::TexturePtr& texture);

struct MaterialBinding {
  int material = -1;          // index into the reader's materials, -1: the default
  bool double_sided = false;  // the bsdf is wrapped in `twosided`
  bool interior_applied = false;  // the interior medium is part of the material
};

// Reads the bsdfs of shapes. One material per distinct surface; a bsdf
// shared through `id` / `<ref>` is read once.
class MaterialReader {
 public:
  MaterialReader(const SceneTree& tree, const std::map<std::string, const Element*>& by_id,
                 usd_scene_import::Problems* problems);

  // The material of a shape's bsdf (a child element or a reference). An
  // `interior` medium (or null) becomes part of the material when the bsdf is
  // a dielectric and the medium is homogeneous; otherwise it is reported as
  // not imported. One material per (bsdf, medium) pair.
  MaterialBinding ForShape(const Element& shape, const Element* interior = nullptr);

  // A homogeneous medium as OpenPBR's transmission volume. False, with a
  // warning, when it cannot be imported.
  bool ReadMedium(const Element& medium, usd_scene_import::OpenPbrInteriorMedium* out);

  // Whether material `index` (from ForShape; -1 is the default) reads texture
  // coordinates: an image, or a checker over uv.
  bool UsesTexcoords(int index) const;

  // Whether material `index` has a normal or a bump map, and whether it has a
  // normal map.
  bool HasNormalMaps(int index) const;
  bool HasNormalMap(int index) const;

  // Material `index` with its normal and bump maps set for a shape whose st
  // lies as `frame` says. The first shape sets the material itself; a later one
  // that needs other values gets a copy named "<name>_uv_<n>", shared by the
  // shapes that need the same. An invalid `frame` returns `index`.
  int ForUvFrame(int index, const UvFrame& frame);

  // The materials found so far (moved out by the interpreter at the end).
  std::vector<MaterialDesc> TakeMaterials() { return std::move(materials_); }

  // Texture lookup used by the tests: reads the texture element `el` as a
  // colour or a float input. Null (with a warning) when it is not supported.
  usd_scene_import::TexturePtr ReadTexture(const Element& el, bool as_color);

  // The colour texture of property `name` of `el` (a nested texture or a
  // reference to one). Null when the property is not a texture (`*present`
  // false) or when the texture is not supported (`*present` true, with a
  // warning).
  usd_scene_import::TexturePtr ReadColorTexture(const Element& el, const std::string& name,
                                                bool* present);

 private:
  struct Resolved {
    usd_scene_import::SurfaceSpec surface;
    bool ok = false;
    bool two_sided = false;
    std::string label;  // the type of the innermost supported bsdf
  };

  struct Reading;  // per-bsdf state (consumed properties)

  const SceneTree& tree_;
  const std::map<std::string, const Element*>& by_id_;
  usd_scene_import::Problems* problems_;
  std::map<const Element*, Resolved> cache_;
  std::set<const Element*> in_progress_;
  std::vector<MaterialDesc> materials_;
  std::map<std::pair<const Element*, const Element*>, int> index_by_element_;
  std::map<std::string, int> counters_;
  // The materials made of one material for shapes with different st.
  struct UvVariants {
    usd_scene_import::SurfaceSpec surface;  // as read, for a frame of unit length
    std::vector<std::pair<UvFrame, int>> made;
  };
  std::map<int, UvVariants> uv_variants_;
  std::set<std::string> approximation_noted_;  // bsdf types already noted once
  bool legacy_ = false;  // a Mitsuba 0.x file
  std::vector<double> dielectric_indices_;  // specular_ior of every dielectric bsdf
  bool dielectric_indices_read_ = false;
  // Tabulated BSDF files already read, by path: the OpenPBR inputs, or an
  // empty surface and the reason the file cannot be used.
  std::map<std::string, std::pair<usd_scene_import::SurfaceSpec, std::string>> measured_;

  // Whether a (non-thin) dielectric bsdf of the scene has the index `ior`
  // (within 1 %).
  bool SceneHasDielectricIndex(double ior);

  void Drop(const Element& el, const std::string& message);
  void Note(const Element& el, const std::string& message);
  // Drop for what is dropped, Note for approximations.
  WarnFn Reporter();

  std::vector<const Element*> NestedBsdfs(const Element& el) const;
  const Element* TextureElement(const Element& el, const std::string& name) const;
  Resolved Resolve(const Element& bsdf, int depth);
  Resolved ResolveLeaf(const Element& b, Reading* r);
  // Mitsuba's `measured` bsdf (an RGL tabulated BSDF file) reduced to one
  // OpenPBR lobe (usd_scene_import/io/measured_bsdf.h).
  Resolved ResolveMeasured(const Element& b);
  int Register(const Resolved& r, const Element& top, const Element* medium = nullptr,
               const usd_scene_import::SurfaceSpec* surface = nullptr);
  void NoteOnce(const Element& el, const std::string& type, const std::string& message);

  // Property readers; they mark the property as consumed.
  bool ReadFloat(const Element& el, Reading* r, const char* name, FloatInput* out);
  bool ReadColor(const Element& el, Reading* r, const char* name, ColorInput* out);
  bool ReadIor(const Element& el, Reading* r, const char* name, double fallback, double* out);
  bool ReadRoughness(const Element& el, Reading* r, double fallback_alpha, bool isotropic_only,
                     usd_scene_import::SurfaceSpec* p, double* constant_alpha);
  usd_scene_import::TexturePtr BuildTexture(const Element& tex, bool as_color, int depth);
};

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_MATERIALS_H
