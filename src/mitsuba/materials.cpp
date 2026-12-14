// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/materials.h"
#include "mitsuba/exr_space.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>

#include "mitsuba/coating.h"
#include "mitsuba/plastic.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/measured_bsdf.h"
#include "usd_scene_import/io/conductor.h"
#include "usd_scene_import/io/problems.h"
#include "usd_scene_import/io/radiometry.h"
#include "usd_scene_import/io/medium.h"
#include "usd_scene_import/io/microfacet.h"
#include "usd_scene_import/io/surface_spec.h"

namespace usd_mitsuba {

namespace {

using usd_scene_import::Affine2;
using usd_scene_import::BinaryTexture;
using usd_scene_import::ConstantColor;
using usd_scene_import::ConstantFloat;
using usd_scene_import::ImageChannels;
using usd_scene_import::ImageTexture;
using usd_scene_import::SurfaceInput;
using usd_scene_import::SurfaceMix;
using usd_scene_import::SurfaceSpec;
using usd_scene_import::TextureNode;
using usd_scene_import::TexturePtr;
using usd_scene_import::Vec3;
using Op = TextureNode::Op;

constexpr int kMaxNesting = 16;
// Mitsuba's defaults for the refractive indices (bk7 glass in air); plastic's
// interior is polypropylene.
constexpr double kDefaultExtIor = 1.000277;
constexpr double kDefaultDielectricIor = 1.5046;
constexpr double kDefaultPlasticIor = 1.49;

struct NamedIorEntry {
  const char* name;
  double value;
};

// The IOR presets of the documentation (the values of Mitsuba's ior.h).
const NamedIorEntry kNamedIors[] = {
    {"vacuum", 1.0},
    {"helium", 1.00004},
    {"hydrogen", 1.00013},
    {"air", 1.00028},
    {"carbon dioxide", 1.00045},
    {"water ice", 1.31},
    {"water", 1.3330},
    {"acetone", 1.36},
    {"ethanol", 1.361},
    {"fused quartz", 1.458},
    {"carbon tetrachloride", 1.461},
    {"pyrex", 1.470},
    {"glycerol", 1.4729},
    {"acrylic glass", 1.49},
    {"polypropylene", 1.49},
    {"benzene", 1.501},
    {"bk7", 1.5046},
    {"sodium chloride", 1.544},
    {"amber", 1.55},
    {"silicone oil", 1.52045},
    {"pet", 1.575},
    {"bromine", 1.661},
    {"diamond", 2.419},
};

const std::set<std::string>& KnownBsdfTypes() {
  static const std::set<std::string> s = {
      "diffuse",      "roughdiffuse", "plastic",         "roughplastic",    "dielectric",
      "thindielectric", "roughdielectric", "conductor",  "roughconductor",  "principled",
      "principledthin", "twosided",   "blendbsdf",       "mask",            "bumpmap",
      "normalmap",    "null",         "coating",         "roughcoating",    "phong",
      "ward",         "hk",           "difftrans",       "hair",            "measured",
      "measured_polarized", "polarizer", "retarder",     "circular",        "pplastic",
      "irawan",       "bump",         "mixturebsdf",     "blend",           "sssbsdf"};
  return s;
}

const std::set<std::string>& KnownTextureTypes() {
  static const std::set<std::string> s = {"bitmap",       "checkerboard", "mesh_attribute",
                                          "volume",       "scale",        "gridtexture",
                                          "ldrtexture",   "wireframe",    "curvature",
                                          "vertexcolors"};
  return s;
}

Vec3 Uniform(double v) { return {v, v, v}; }


// Applies `fn` to every open_pbr_surface of `s`: `s` itself, or the surfaces
// below its mixes (which are copied first: a mix is shared between copies).
void ForEachLeaf(SurfaceSpec* s, const std::function<void(SurfaceSpec&)>& fn) {
  if (s->mix) {
    auto mix = std::make_shared<SurfaceMix>(*s->mix);
    ForEachLeaf(&mix->bg, fn);
    ForEachLeaf(&mix->fg, fn);
    s->mix = mix;
  } else {
    fn(*s);
  }
}

// ---- setting inputs of a surface from what was read

void Put(SurfaceSpec* p, const char* name, const FloatInput& in) {
  if (!in.set) return;
  if (in.texture) p->SetTexture(name, SurfaceInput::Type::kFloat, in.texture);
  else p->SetFloat(name, in.value);
}

void Put(SurfaceSpec* p, const char* name, const ColorInput& in) {
  if (!in.set) return;
  if (in.texture) p->SetTexture(name, SurfaceInput::Type::kColor, in.texture);
  else p->SetColor(name, in.value);
}

bool HasTexture(const SurfaceSpec& p, const char* name) {
  const SurfaceInput* in = p.Find(name);
  return in && in->value.texture;
}

// A texture times a constant colour.
TexturePtr TimesColor(TexturePtr source, const Vec3& factor) {
  return BinaryTexture(Op::kMultiply, std::move(source), ConstantColor(factor));
}

bool IsWhite(const Vec3& c) { return c[0] == 1 && c[1] == 1 && c[2] == 1; }

bool NearWhite(const Vec3& c) {
  return std::fabs(c[0] - 1) < 1e-6 && std::fabs(c[1] - 1) < 1e-6 && std::fabs(c[2] - 1) < 1e-6;
}

double Mean(const Vec3& c) { return (c[0] + c[1] + c[2]) / 3.0; }

}  // namespace

bool NamedIor(std::string_view name, double* ior) {
  for (const NamedIorEntry& e : kNamedIors) {
    if (name == e.name) {
      *ior = e.value;
      return true;
    }
  }
  return false;
}

DielectricIndex DielectricInteriorIndex(double int_ior, double ext_ior) {
  DielectricIndex d;
  const double ratio = int_ior / ext_ior;
  if (ext_ior > kAmbientIorMax && int_ior >= 1) {
    d.kind = DielectricIndex::Kind::kEmbedded;
    d.specular_ior = int_ior;
    d.enclosing = ext_ior;
  } else if (ratio < 1 / kAmbientIorMax) {
    d.kind = DielectricIndex::Kind::kBubble;
    d.specular_ior = 1;
    d.enclosing = 1 / ratio;
  } else {
    d.specular_ior = ratio;
  }
  return d;
}

namespace {

// The specular_ior of a dielectric element as ResolveLeaf sets it, without
// reporting anything.
bool DielectricElementIndex(const Element& el, double* ior) {
  if (el.tag != "bsdf" || (el.type != "dielectric" && el.type != "roughdielectric")) return false;
  auto read = [&](const char* name, double fallback) {
    const Value* v = FindProp(el, name);
    double out = fallback;
    if (!v) return out;
    if ((v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) && v->number > 0 &&
        std::isfinite(v->number))
      return v->number;
    if (v->kind == Value::Kind::kString && NamedIor(v->text, &out)) return out;
    return fallback;
  };
  *ior = DielectricInteriorIndex(read("int_ior", kDefaultDielectricIor),
                                 read("ext_ior", kDefaultExtIor))
             .specular_ior;
  return true;
}

void CollectDielectricIndices(const Element& el, std::vector<double>* out) {
  double ior = 0;
  if (DielectricElementIndex(el, &ior)) out->push_back(ior);
  for (const Element& child : el.children) CollectDielectricIndices(child, out);
}

std::string IndexText(double v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.3g", v);
  return buf;
}

}  // namespace

bool MaterialReader::SceneHasDielectricIndex(double ior) {
  if (!dielectric_indices_read_) {
    CollectDielectricIndices(tree_.root, &dielectric_indices_);
    dielectric_indices_read_ = true;
  }
  for (double v : dielectric_indices_)
    if (std::fabs(v - ior) <= 0.01 * ior) return true;
  return false;
}

SurfaceSpec DefaultSurface() {
  SurfaceSpec p;
  p.SetColor("base_color", Uniform(0.5));
  p.SetFloat("specular_weight", 0.0);
  return p;
}

SurfaceSpec WithEmission(const SurfaceSpec& surface, double luminance, const Vec3& color) {
  SurfaceSpec out = surface;
  ForEachLeaf(&out, [&](SurfaceSpec& p) {
    p.SetFloat("emission_luminance", luminance);
    p.SetColor("emission_color", color);
  });
  return out;
}

SurfaceSpec WithEmission(const SurfaceSpec& surface, const usd_scene_import::TexturePtr& radiance) {
  SurfaceSpec out = surface;
  ForEachLeaf(&out, [&](SurfaceSpec& p) {
    p.SetFloat("emission_luminance", 1.0);
    p.SetTexture("emission_color", usd_scene_import::SurfaceInput::Type::kColor, radiance);
  });
  return out;
}

struct MaterialReader::Reading {
  const Element* el = nullptr;
  std::set<std::string> used;
};

MaterialReader::MaterialReader(const SceneTree& tree,
                               const std::map<std::string, const Element*>& by_id,
                               usd_scene_import::Problems* problems)
    : tree_(tree), by_id_(by_id), problems_(problems) {
  legacy_ = std::atoi(tree.version.c_str()) < 2;
}

void MaterialReader::Drop(const Element& el, const std::string& message) {
  usd_scene_import::AddDropped(problems_, el.line,
                               (el.file == 0 ? "" : "(in an included file) ") + message);
}

MaterialReader::Resolved MaterialReader::ResolveMeasured(const Element& b) {
  namespace fs = std::filesystem;
  Resolved out;
  const Value* v = FindProp(b, "filename");
  const std::string name = v && v->kind == Value::Kind::kString ? v->text : std::string();
  if (name.empty()) {
    Drop(b, "a \"measured\" bsdf without a filename is dropped; the surface gets the default "
            "grey material");
    return out;
  }
  // The file is looked for as images are: absolute, or in the folders of the
  // file that names it.
  std::vector<std::string> candidates;
  const fs::path given = fs::u8path(name);
  if (given.is_absolute()) {
    candidates.push_back(given.lexically_normal().u8string());
  } else if (b.file >= 0 && static_cast<size_t>(b.file) < tree_.file_dirs.size()) {
    for (const std::string& dir : tree_.file_dirs[static_cast<size_t>(b.file)])
      candidates.push_back((fs::u8path(dir) / given).lexically_normal().u8string());
  }
  for (const std::string& path : candidates) {
    if (!usd_scene_import::NetworkPathRefusal(path).empty()) continue;
    std::error_code ec;
    if (!fs::exists(fs::u8path(path), ec)) continue;
    auto cached = measured_.find(path);
    if (cached == measured_.end()) {
      std::string bytes, error;
      SurfaceSpec surface;
      if (usd_scene_import::ReadLocalFile(path, size_t(1) << 30, &bytes, &error))
        usd_scene_import::MeasuredBsdfToOpenPbr(bytes, &surface, &error);
      else
        error = "it cannot be read";
      cached = measured_.emplace(path, std::make_pair(std::move(surface), error)).first;
    }
    if (!cached->second.second.empty()) {
      Drop(b, "the file of a \"measured\" bsdf cannot be used (" + cached->second.second +
                  "); the surface gets the default grey material");
      return out;
    }
    out.surface = cached->second.first;
    out.ok = true;
    NoteOnce(b, "measured", usd_scene_import::kMeasuredBsdfNote);
    return out;
  }
  Drop(b, "the file of a \"measured\" bsdf is not found; the surface gets the default grey "
          "material");
  return out;
}

WarnFn MaterialReader::Reporter() {
  return {[this](const Element& e, const std::string& m) { Drop(e, m); },
          [this](const Element& e, const std::string& m) { Note(e, m); }};
}

void MaterialReader::Note(const Element& el, const std::string& message) {
  usd_scene_import::AddWarning(problems_, el.line,
                               (el.file == 0 ? "" : "(in an included file) ") + message);
}

void MaterialReader::NoteOnce(const Element& el, const std::string& type,
                              const std::string& message) {
  if (approximation_noted_.insert(type).second) Note(el, message);
}

// ---- nested elements and properties

std::vector<const Element*> MaterialReader::NestedBsdfs(const Element& el) const {
  std::vector<const Element*> out;
  auto add_ref = [&](size_t i) {
    auto it = by_id_.find(el.refs[i]);
    if (it != by_id_.end() && it->second->tag == "bsdf") out.push_back(it->second);
  };
  size_t ref = 0;
  for (size_t j = 0; j < el.children.size(); ++j) {
    while (ref < el.refs.size() && ref < el.ref_position.size() && el.ref_position[ref] <= j)
      add_ref(ref++);
    if (el.children[j].tag == "bsdf") out.push_back(&el.children[j]);
  }
  while (ref < el.refs.size()) add_ref(ref++);
  return out;
}

const Element* MaterialReader::TextureElement(const Element& el, const std::string& name) const {
  for (const Element& c : el.children)
    if (c.tag == "texture" && c.name == name) return &c;
  const Value* v = FindProp(el, name);
  if (v && v->kind == Value::Kind::kRef) {
    auto it = by_id_.find(v->text);
    if (it != by_id_.end() && it->second->tag == "texture") return it->second;
  }
  return nullptr;
}

bool MaterialReader::ReadFloat(const Element& el, Reading* r, const char* name, FloatInput* out) {
  r->used.insert(name);
  if (const Element* t = TextureElement(el, name)) {
    TexturePtr tex = BuildTexture(*t, false, 0);
    if (!tex) return false;
    out->SetTexture(tex);
    return true;
  }
  const Value* v = FindProp(el, name);
  if (!v) return false;
  if ((v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) &&
      std::isfinite(v->number)) {
    *out = v->number;
    return true;
  }
  if (v->kind == Value::Kind::kRgb) {
    *out = Mean(v->srgb ? usd_scene_import::SrgbToLinear(v->vec) : v->vec);
    Note(el, std::string("the colour given for ") + name + " is averaged to one number");
    return true;
  }
  Drop(el, std::string("the property ") + name + " has a type that cannot be used and is ignored");
  return false;
}

bool MaterialReader::ReadColor(const Element& el, Reading* r, const char* name, ColorInput* out) {
  r->used.insert(name);
  if (const Element* t = TextureElement(el, name)) {
    TexturePtr tex = BuildTexture(*t, true, 0);
    if (!tex) return false;
    out->SetTexture(tex);
    return true;
  }
  Vec3 rgb{};
  const WarnFn warn = Reporter();
  const int got = ReadRgbProperty(el, name, warn, &rgb, SpectrumUse::kReflectance);
  if (got <= 0) return false;
  *out = rgb;
  return true;
}

bool MaterialReader::ReadIor(const Element& el, Reading* r, const char* name, double fallback,
                             double* out) {
  r->used.insert(name);
  *out = fallback;
  const Value* v = FindProp(el, name);
  if (!v) return false;
  if ((v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) && v->number > 0 &&
      std::isfinite(v->number)) {
    *out = v->number;
    return true;
  }
  if (v->kind == Value::Kind::kString) {
    if (NamedIor(v->text, out)) return true;
    *out = fallback;
    Drop(el, std::string("the name given for ") + name + " is not one of the known index of "
                 "refraction names; the default is used");
    return false;
  }
  Drop(el, std::string("the property ") + name + " is not a positive number or a known name and "
               "is ignored");
  return false;
}

// Sets specular_roughness_anisotropy from `a`. OpenPBR stretches the
// roughness along the tangent; when Mitsuba's long axis is the bitangent
// (alpha_v > alpha_u), the tangent is turned by 90 degrees in the tangent plane
// (geometry_tangent fed by the bitangent), which swaps the axes.
static void SetAnisotropy(const usd_scene_import::OpenPbrRoughness& a, SurfaceSpec* p) {
  if (!(a.anisotropy > 0)) return;
  p->SetFloat("specular_roughness_anisotropy", a.anisotropy);
  if (a.swapped_axes)
    p->SetTexture("geometry_tangent", SurfaceInput::Type::kVector3,
                  usd_scene_import::BitangentTexture());
}

// Roughness from `alpha`, or `alpha_u` and `alpha_v`. Sets specular_roughness
// (and its anisotropy). `constant_alpha` gets the isotropic alpha as a number
// for the albedo match of plastics (the fallback when it is a texture).
bool MaterialReader::ReadRoughness(const Element& el, Reading* r, double fallback_alpha,
                                   bool isotropic_only, SurfaceSpec* p, double* constant_alpha) {
  FloatInput alpha, au, av;
  ReadFloat(el, r, "alpha", &alpha);
  if (isotropic_only) {
    for (const char* n : {"alpha_u", "alpha_v"})
      if (FindProp(el, n) || TextureElement(el, n)) {
        r->used.insert(n);
        Drop(el, "alpha_u and alpha_v are not part of this bsdf and are ignored");
      }
  } else {
    ReadFloat(el, r, "alpha_u", &au);
    ReadFloat(el, r, "alpha_v", &av);
  }
  *constant_alpha = fallback_alpha;

  // Mitsuba's default distribution is Beckmann; its alpha is scaled to a GGX
  // alpha (BeckmannToGgxAlpha). Other distributions keep their alpha.
  const Value* distribution = FindProp(el, "distribution");
  const bool beckmann = !distribution || distribution->kind != Value::Kind::kString ||
                        distribution->text == "beckmann";
  const auto to_ggx = [beckmann](double a) {
    return beckmann ? BeckmannToGgxAlpha(a) : a;
  };

  if (alpha.texture || au.texture || av.texture) {
    TexturePtr source = alpha.texture ? alpha.texture : (au.texture ? au.texture : av.texture);
    if ((au.texture || av.texture) && !alpha.texture && (!au.texture || !av.texture ||
                                                          au.texture != av.texture))
      Drop(el, "a texture on only one of alpha_u and alpha_v (anisotropic roughness) is not "
               "supported; its texture is used for both");
    // roughness = sqrt(alpha)
    p->SetTexture("specular_roughness", SurfaceInput::Type::kFloat,
                  BinaryTexture(Op::kPower,
                                BinaryTexture(Op::kMultiply, source, ConstantFloat(to_ggx(1))),
                                ConstantFloat(0.5)));
    return true;
  }
  const double base = to_ggx(alpha.set ? alpha.value : fallback_alpha);
  const double u = au.set ? to_ggx(au.value) : base, v = av.set ? to_ggx(av.value) : base;
  const usd_scene_import::OpenPbrRoughness a = usd_scene_import::OpenPbrRoughnessFromAlphas(u, v);
  p->SetFloat("specular_roughness", a.roughness);
  SetAnisotropy(a, p);
  *constant_alpha = 0.5 * (u + v);
  return true;
}

// ---- textures

TexturePtr MaterialReader::ReadTexture(const Element& el, bool as_color) {
  return BuildTexture(el, as_color, 0);
}

TexturePtr MaterialReader::ReadColorTexture(const Element& el, const std::string& name,
                                            bool* present) {
  const Element* t = TextureElement(el, name);
  *present = t != nullptr;
  return t ? BuildTexture(*t, true, 0) : nullptr;
}

TexturePtr MaterialReader::BuildTexture(const Element& el, bool as_color, int depth) {
  if (depth > kMaxNesting) {
    Drop(el, "textures are nested too deeply and the texture is dropped");
    return nullptr;
  }
  Affine2 to_uv;
  if (const Value* v = FindProp(el, "to_uv")) {
    if (v->kind == Value::Kind::kTransform)
      to_uv = usd_scene_import::AffineFromMat4(v->matrix);
    else
      Drop(el, "to_uv is not a transform and is ignored");
  }
  const Affine2 flip = usd_scene_import::FlipV();

  auto string_prop = [&](const char* name) {
    const Value* v = FindProp(el, name);
    return v && v->kind == Value::Kind::kString ? v->text : std::string();
  };

  if (el.type == "bitmap") {
    const std::string filename = string_prop("filename");
    if (filename.empty()) {
      Drop(el, "a bitmap texture without a filename is dropped");
      return nullptr;
    }
    const Value* raw_prop = FindProp(el, "raw");
    const bool raw = raw_prop && raw_prop->kind == Value::Kind::kBoolean && raw_prop->boolean;
    const bool ldr = HasLdrExtension(filename);
    usd_scene_import::ImageSource image;
    image.file = AssetPathFor(el, tree_, filename);
    // A number is read as Mitsuba reads it: the image is decoded as a colour
    // (8-bit files are sRGB unless `raw`) and reduced to its luminance.
    image.color_space = raw ? "" : (ldr ? "srgb_texture" : "lin_rec709");
    if (!ldr) {
      // Mitsuba converts an EXR whose chromaticities are not Rec. 709 to
      // Rec. 709 when it loads it, also for a raw image. The file is not
      // rewritten: the image carries the colour space as a tag instead.
      const ExrSpace space = ExrSpaceOf(el, tree_, filename);
      if (space.kind == ExrSpace::Kind::kTagged) {
        image.color_space = space.tag;
        Note(el, "the EXR has chromaticities other than Rec. 709 and the image is tagged " +
                     space.tag + "; Mitsuba converts without a white point adaptation, the "
                     "renderer's conversion of the tag may adapt");
      } else if (space.kind == ExrSpace::Kind::kXyz) {
        Note(el, "the EXR holds XYZ values, which Mitsuba converts to RGB; they are read as "
                 "Rec. 709 here");
      } else if (space.kind == ExrSpace::Kind::kUnknown) {
        Note(el, "the EXR has chromaticities that no colour space tag expresses; they are "
                 "ignored and the image is read as Rec. 709");
      }
    }
    // Mitsuba names: repeat, mirror, clamp (0.6 adds zero and one).
    auto wrap = [&](const std::string& mode) {
      if (mode.empty() || mode == "repeat") return std::string("periodic");
      if (mode == "mirror") return std::string("mirror");
      if (mode == "clamp") return std::string("clamp");
      Note(el, "a wrap mode other than repeat, mirror or clamp is read as clamp");
      return std::string("clamp");
    };
    const std::string both = string_prop("wrap_mode");
    image.wrap_u = wrap(!string_prop("wrap_mode_u").empty() ? string_prop("wrap_mode_u") : both);
    image.wrap_v = wrap(!string_prop("wrap_mode_v").empty() ? string_prop("wrap_mode_v") : both);
    image.closest = string_prop("filter_type") == "nearest";
    if (FindProp(el, "gamma"))
      Note(el, "the gamma of a bitmap is not imported; sRGB or linear is chosen from the file "
               "type and `raw`");
    if (FindProp(el, "channel"))
      Drop(el, "the channel of a bitmap is not imported; all channels are read");
    // Mitsuba's v = 0 is the top row of the image: look up with F . to_uv . F.
    image.uv = usd_scene_import::Compose(flip, usd_scene_import::Compose(to_uv, flip));
    return ImageTexture(image, as_color ? ImageChannels::kColor : ImageChannels::kLuminance);
  }

  if (el.type == "checkerboard") {
    Affine2 two;
    two.a = 2;
    two.d = 2;
    // Cells of floor(2 uv) in Mitsuba's coordinates: color0 where floor(2u) + floor(2v) is even.
    const Affine2 uv = usd_scene_import::Compose(two, usd_scene_import::Compose(to_uv, flip));
    // One side of the checkerboard: a nested texture, or a constant.
    auto side = [&](const char* name, double fallback) -> TexturePtr {
      Vec3 value = Uniform(fallback);
      if (const Element* t = TextureElement(el, name)) {
        // A nested texture that is not supported leaves the fallback value.
        if (TexturePtr nested = BuildTexture(*t, as_color, depth + 1)) return nested;
      } else {
        Vec3 rgb{};
        const WarnFn warn = Reporter();
        if (ReadRgbProperty(el, name, warn, &rgb, SpectrumUse::kReflectance) > 0)
          value = as_color ? rgb : Uniform(Mean(rgb));
      }
      return as_color ? ConstantColor(value) : ConstantFloat(value[0]);
    };
    TexturePtr even = side("color0", 0.4);
    TexturePtr odd = side("color1", 0.2);
    return usd_scene_import::CheckerTexture(even, odd, uv);
  }

  if (el.type == "scale") {
    // Mitsuba 0.5/0.6: a nested texture times `scale`.
    const Element* nested = nullptr;
    for (const Element& c : el.children)
      if (c.tag == "texture") {
        nested = &c;
        break;
      }
    if (!nested) {
      Drop(el, "a scale texture without a nested texture is dropped");
      return nullptr;
    }
    TexturePtr source = BuildTexture(*nested, as_color, depth + 1);
    if (!source) return nullptr;
    double factor = 1;
    if (const Value* v = FindProp(el, "scale"))
      if (v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) factor = v->number;
    return BinaryTexture(Op::kMultiply, source,
                         as_color ? ConstantColor(Uniform(factor)) : ConstantFloat(factor));
  }

  if (el.type == "mesh_attribute") {
    // The attribute of the shape the material is evaluated on: a primvar the
    // mesh carries. Vertex colours are the mesh's displayColor; other vertex
    // attributes and face attributes are authored on the mesh under their
    // Mitsuba name (face ones as "uniform" primvars, constant over each face).
    const std::string name = string_prop("name");
    TexturePtr source;
    if (name == "vertex_color") {
      source = usd_scene_import::PrimvarTexture(
          "displayColor", as_color ? usd_scene_import::ValueType::kColor
                                   : usd_scene_import::ValueType::kFloat);
    } else if ((name.rfind("vertex_", 0) == 0 && name.size() > 7) ||
               (name.rfind("face_", 0) == 0 && name.size() > 5)) {
      source = usd_scene_import::PrimvarTexture(
          name, as_color ? usd_scene_import::ValueType::kColor : usd_scene_import::ValueType::kFloat);
    } else {
      Drop(el, "a mesh_attribute needs a name that starts with vertex_ or face_ and is dropped");
      return nullptr;
    }
    if (const Value* v = FindProp(el, "scale")) {
      if ((v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) && v->number != 1)
        source = BinaryTexture(Op::kMultiply, source,
                               as_color ? ConstantColor(Uniform(v->number))
                                        : ConstantFloat(v->number));
    }
    return source;
  }

  const std::string quoted = KnownTextureTypes().count(el.type)
                                 ? "a texture of type \"" + el.type + "\""
                                 : std::string("a texture of an unrecognised type");
  Drop(el, quoted + " is not supported and is dropped (only bitmap, checkerboard, "
                    "mesh_attribute and scale are)");
  return nullptr;
}

// ---- bsdfs

namespace {

// The luminance-normalised colour of a constant (the tint of Disney's
// `spec_tint` and `sheen_tint`).
Vec3 TintOf(const Vec3& base) {
  const double y = usd_scene_import::Luminance(base);
  if (!(y > 0)) return Uniform(1);
  return {base[0] / y, base[1] / y, base[2] / y};
}

Vec3 Mix3(const Vec3& a, const Vec3& b, double t) {
  return {a[0] * (1 - t) + b[0] * t, a[1] * (1 - t) + b[1] * t, a[2] * (1 - t) + b[2] * t};
}

}  // namespace

MaterialReader::Resolved MaterialReader::ResolveLeaf(const Element& b, Reading* r) {
  Resolved out;
  const std::string& type = b.type;
  SurfaceSpec p;
  out.label = type;

  const bool rough = type.rfind("rough", 0) == 0;
  auto distribution_note = [&]() {
    r->used.insert("distribution");
    r->used.insert("sample_visible");
    const Value* d = FindProp(b, "distribution");
    const std::string name = d && d->kind == Value::Kind::kString ? d->text : "beckmann";
    if (rough && name != "ggx")
      Note(b, "the Beckmann distribution is rendered with OpenPBR's GGX; its alpha is mapped to "
              "the GGX alpha that fits the cosine-weighted lobe best (alpha / 1.1), "
              "and the tail is longer");
  };

  if (type == "diffuse" || type == "roughdiffuse") {
    ColorInput refl;
    if (!ReadColor(b, r, "reflectance", &refl)) refl = Uniform(0.5);
    Put(&p, "base_color", refl);
    p.SetFloat("specular_weight", 0.0);
    if (type == "roughdiffuse") {
      r->used.insert("alpha");
      r->used.insert("use_fast_approx");
      Note(b, "a roughdiffuse bsdf (Oren-Nayar) is rendered as a Lambertian diffuse surface");
    }
  } else if (type == "plastic" || type == "roughplastic") {
    double eta = 1, ext = 1, int_ior = 1;
    ReadIor(b, r, "int_ior", kDefaultPlasticIor, &int_ior);
    ReadIor(b, r, "ext_ior", kDefaultExtIor, &ext);
    eta = int_ior / ext;
    r->used.insert("nonlinear");
    const Value* nl = FindProp(b, "nonlinear");
    const bool nonlinear = nl && nl->kind == Value::Kind::kBoolean && nl->boolean;
    distribution_note();
    double alpha = 0;
    // The albedo match evaluates Mitsuba's own interface: its distribution and
    // alpha (the GGX alpha above is OpenPBR's).
    PlasticInterface mitsuba{eta, 0, false};
    if (rough) {
      ReadRoughness(b, r, 0.1, true, &p, &alpha);
      if (HasTexture(p, "specular_roughness"))
        Note(b, "the plastic's alpha is a texture; the albedo match uses alpha 0.1");
      const Value* d = FindProp(b, "distribution");
      mitsuba.beckmann = !d || d->kind != Value::Kind::kString || d->text == "beckmann";
      const Value* a = FindProp(b, "alpha");
      mitsuba.alpha = a && (a->kind == Value::Kind::kFloat || a->kind == Value::Kind::kInteger) &&
                              std::isfinite(a->number) && a->number >= 0
                          ? a->number
                          : 0.1;
    } else {
      p.SetFloat("specular_roughness", 0.0);
    }
    ColorInput diffuse;
    const bool has_diffuse = ReadColor(b, r, "diffuse_reflectance", &diffuse);
    if (!has_diffuse) diffuse = Uniform(0.5);
    if (diffuse.texture && nonlinear) {
      // The constant path's solve per texel: R / (offset - slope R), clamped
      // to [0, 1] as a constant is.
      const PlasticNonlinearTerms k = PlasticNonlinearTermsFor(mitsuba, alpha);
      const TexturePtr denominator =
          BinaryTexture(Op::kSubtract, ConstantColor(Uniform(k.offset)),
                        BinaryTexture(Op::kMultiply, diffuse.texture, ConstantFloat(k.slope)));
      const TexturePtr ratio = BinaryTexture(Op::kDivide, diffuse.texture, denominator);
      p.SetTexture("base_color", SurfaceInput::Type::kColor,
                   BinaryTexture(Op::kMin, BinaryTexture(Op::kMax, ratio, ConstantFloat(0)),
                                 ConstantFloat(1)));
    } else if (diffuse.texture) {
      p.SetTexture("base_color", SurfaceInput::Type::kColor,
                   TimesColor(diffuse.texture, Uniform(PlasticLinearFactor(mitsuba, alpha))));
    } else {
      const PlasticBaseColor m = PlasticBaseColorFor(diffuse.value, mitsuba, alpha, nonlinear);
      if (m.clamped)
        Note(b, "the diffuse_reflectance needs an albedo outside OpenPBR's base_color range in " +
                    std::to_string(m.clamped) + " channel(s); it is clamped");
      p.SetColor("base_color", m.color);
    }
    p.SetFloat("specular_weight", 1.0);
    p.SetFloat("specular_ior", eta);
    ColorInput spec;
    if (ReadColor(b, r, "specular_reflectance", &spec)) {
      if (spec.texture)
        Drop(b, "a textured specular_reflectance is not imported");
      else if (!IsWhite(spec.value))
        p.SetColor("specular_color", spec.value);
    }
  } else if (type == "dielectric" || type == "thindielectric" || type == "roughdielectric") {
    double int_ior = 1, ext = 1;
    ReadIor(b, r, "int_ior", kDefaultDielectricIor, &int_ior);
    ReadIor(b, r, "ext_ior", kDefaultExtIor, &ext);
    distribution_note();
    p.SetColor("base_color", Uniform(1));
    p.SetFloat("transmission_weight", 1.0);
    if (type == "thindielectric") {
      p.SetFloat("specular_ior", int_ior / ext);  // a sheet: only the ratio matters
    } else {
      const DielectricIndex d = DielectricInteriorIndex(int_ior, ext);
      p.SetFloat("specular_ior", d.specular_ior);
      if (d.kind == DielectricIndex::Kind::kEmbedded)
        Note(b, "ext_ior " + IndexText(ext) + " is not the ambient air or vacuum: specular_ior is "
                "the interior's own index, int_ior " + IndexText(int_ior) + ", as renderers that "
                "track nested dielectrics expect (they divide it by the enclosing material's "
                "index); one that does not sees it against air");
      else if (d.kind == DielectricIndex::Kind::kBubble)
        Note(b, "int_ior / ext_ior " + IndexText(int_ior / ext) + " is below 1: read as a "
                "bubble of air in a material of index " + IndexText(d.enclosing) +
                "; specular_ior is 1, the bubble's own index, as renderers that track nested "
                "dielectrics expect; one that does not shows no surface there");
      if (d.kind != DielectricIndex::Kind::kAmbient && !SceneHasDielectricIndex(d.enclosing))
        Note(b, "no dielectric in the scene has the index " + IndexText(d.enclosing) +
                " this surface expects around it; with nested dielectrics its relative index "
                "differs from Mitsuba's");
    }
    if (rough) {
      double alpha = 0;
      ReadRoughness(b, r, 0.1, false, &p, &alpha);
    } else {
      p.SetFloat("specular_roughness", 0.0);
    }
    ColorInput trans, spec;
    if (ReadColor(b, r, "specular_transmittance", &trans)) {
      if (trans.texture)
        p.SetTexture("transmission_color", SurfaceInput::Type::kColor, trans.texture);
      else if (!IsWhite(trans.value))
        p.SetColor("transmission_color", trans.value);
    }
    if (ReadColor(b, r, "specular_reflectance", &spec)) {
      if (spec.texture)
        Drop(b, "a textured specular_reflectance is not imported");
      else if (!IsWhite(spec.value))
        p.SetColor("specular_color", spec.value);
    }
    if (type == "thindielectric") p.SetBool("geometry_thin_walled", true);
  } else if (type == "conductor" || type == "roughconductor") {
    distribution_note();
    r->used.insert("material");
    r->used.insert("eta");
    r->used.insert("k");
    double ext = 1;
    ReadIor(b, r, "ext_eta", 1.0, &ext);
    const Value* material = FindProp(b, "material");
    std::string name = material && material->kind == Value::Kind::kString
                           ? material->text
                           : (legacy_ ? "Cu" : "none");
    // Mitsuba also accepts the name of a table measured by Palik, with a "_palik" suffix.
    const std::string palik_suffix = "_palik";
    if (name.size() > palik_suffix.size() &&
        name.compare(name.size() - palik_suffix.size(), palik_suffix.size(), palik_suffix) == 0)
      name.resize(name.size() - palik_suffix.size());
    usd_scene_import::ComplexIor ior;
    bool mirror = false;
    const bool has_eta = FindProp(b, "eta") || TextureElement(b, "eta");
    const bool has_k = FindProp(b, "k") || TextureElement(b, "k");
    if (name == "none" && !has_eta && !has_k) {
      mirror = true;
    } else {
      if (name != "none" && !usd_scene_import::FindNamedMetal(name, &ior)) {
        Drop(b, "the conductor material is not in the table of metals; copper is used");
        usd_scene_import::FindNamedMetal("Cu", &ior);
      }
      if (name == "none") ior.k = Uniform(1);  // Mitsuba's defaults when only eta is given
      for (const char* which : {"eta", "k"}) {
        if (TextureElement(b, which)) {
          Drop(b, std::string("a textured ") + which + " is not supported; the default is used");
          continue;
        }
        Vec3 rgb{};
        const WarnFn warn = Reporter();
        if (ReadRgbProperty(b, which, warn, &rgb, SpectrumUse::kReflectance) > 0)
          (std::string(which) == "eta" ? ior.eta : ior.k) = rgb;
      }
      for (int i = 0; i < 3; ++i) {
        ior.eta[i] /= ext;
        ior.k[i] /= ext;
      }
    }
    if (rough) {
      double alpha = 0;
      ReadRoughness(b, r, 0.1, false, &p, &alpha);
    } else {
      p.SetFloat("specular_roughness", 0.0);
    }
    ColorInput spec;
    const bool has_spec = ReadColor(b, r, "specular_reflectance", &spec);
    // A mirror reflects everything: a conductor with a huge k.
    if (mirror) {
      ior.eta = Uniform(1);
      ior.k = Uniform(1e4);
    }
    p.SetFloat("base_metalness", 1.0);
    if (has_spec && spec.texture) {
      // A texture cannot go to the float specular_weight, so it scales F0 only: the
      // reflectance still reaches 1 at grazing angles.
      const usd_scene_import::ConductorInputs plain =
          usd_scene_import::ConductorOpenPbrInputs(ior, Uniform(1));
      p.SetTexture("base_color", SurfaceInput::Type::kColor,
                   TimesColor(spec.texture, plain.base_color));
      if (!NearWhite(plain.specular_color)) p.SetColor("specular_color", plain.specular_color);
      Note(b, "a textured specular_reflectance scales the reflectance at normal incidence only");
    } else {
      // The scale multiplies the whole Fresnel curve, so it goes to specular_weight.
      const usd_scene_import::ConductorInputs in =
          usd_scene_import::ConductorOpenPbrInputs(ior, has_spec ? spec.value : Uniform(1));
      Vec3 base = in.base_color;
      // A mirror's F0 is 1 up to the huge k used for it.
      for (int i = 0; i < 3; ++i)
        if (std::fabs(base[i] - 1) < 1e-6) base[i] = 1;
      p.SetColor("base_color", base);
      if (!NearWhite(in.specular_color)) p.SetColor("specular_color", in.specular_color);
      if (in.specular_weight != 1) p.SetFloat("specular_weight", in.specular_weight);
    }
  } else if (type == "principled" || type == "principledthin") {
    // principledthin is the same model on a thin sheet: no metallic,
    // specular or clearcoat, plus diff_trans.
    const bool thin = type == "principledthin";
    r->used.insert("diffuse_reflectance_sampling_rate");
    r->used.insert("main_specular_sampling_rate");
    r->used.insert("clearcoat_sampling_rate");
    r->used.insert("specular_reflectance_sampling_rate");
    r->used.insert("spec_trans_sampling_rate");
    r->used.insert("diff_trans_sampling_rate");
    ColorInput base;
    if (!ReadColor(b, r, "base_color", &base)) base = Uniform(0.5);
    Put(&p, "base_color", base);
    FloatInput metallic, roughness, aniso, spec_trans, specular, spec_tint, sheen, sheen_tint,
        flatness, clearcoat, gloss, eta, diff_trans;
    if (!thin) ReadFloat(b, r, "metallic", &metallic);
    ReadFloat(b, r, "roughness", &roughness);
    ReadFloat(b, r, "anisotropic", &aniso);
    ReadFloat(b, r, "spec_trans", &spec_trans);
    if (!thin) ReadFloat(b, r, "specular", &specular);
    ReadFloat(b, r, "eta", &eta);
    ReadFloat(b, r, "spec_tint", &spec_tint);
    ReadFloat(b, r, "sheen", &sheen);
    ReadFloat(b, r, "sheen_tint", &sheen_tint);
    ReadFloat(b, r, "flatness", &flatness);
    if (!thin) {
      ReadFloat(b, r, "clearcoat", &clearcoat);
      ReadFloat(b, r, "clearcoat_gloss", &gloss);
    } else {
      ReadFloat(b, r, "diff_trans", &diff_trans);
    }
    // Mitsuba's defaults (principledthin: eta 1.5, the same F0 as specular 0.5).
    if (!roughness.set) roughness = 0.5;
    if (!specular.set && !eta.set) specular = 0.5;
    if (thin) p.SetBool("geometry_thin_walled", true);
    if (diff_trans.set && (diff_trans.texture || diff_trans.value > 0)) {
      if (diff_trans.texture) {
        Drop(b, "a textured diff_trans is not imported");
      } else {
        // Mitsuba sends diff_trans / 2 of the diffuse energy through the sheet
        // (diff_trans 0 to 2). OpenPBR's thin-walled subsurface is a sheet of
        // colour subsurface_color that splits its light between diffuse
        // reflection and transmission by subsurface_scatter_anisotropy (equal
        // at 0); taking the transmitted share as (1 + g) / 2 gives g =
        // diff_trans - 1.
        const double dt = std::clamp(diff_trans.value, 0.0, 2.0);
        p.SetFloat("subsurface_weight", 1.0);
        if (base.texture) {
          Put(&p, "subsurface_color", base);
          p.SetFloat("subsurface_scatter_anisotropy", dt - 1.0);
        } else {
          // Reflected base (1 - dt / 2), transmitted base dt / 2.
          const usd_scene_import::ThinWalledSubsurface sheet =
              usd_scene_import::ThinWalledSubsurfaceFromAlbedos(
                  {base.value[0] * (1 - dt / 2), base.value[1] * (1 - dt / 2),
                   base.value[2] * (1 - dt / 2)},
                  {base.value[0] * dt / 2, base.value[1] * dt / 2, base.value[2] * dt / 2});
          p.SetColor("subsurface_color", sheet.color);
          p.SetFloat("subsurface_scatter_anisotropy", sheet.anisotropy);
        }
        NoteOnce(b, "principledthin.diff_trans",
                 "diff_trans of principledthin is mapped to OpenPBR's thin-walled subsurface; "
                 "the split between diffuse reflection and transmission is an approximation");
      }
    }

    Put(&p, "base_metalness", metallic);
    // Mitsuba's GGX alpha is roughness^2 (clamped from below), so the
    // roughness carries over as it is.
    const double rough_value = roughness.IsConstant() ? roughness.value : 0.5;
    if (roughness.texture)
      p.SetTexture("specular_roughness", SurfaceInput::Type::kFloat, roughness.texture);
    else
      p.SetFloat("specular_roughness", rough_value);
    if (aniso.set) {
      if (aniso.IsConstant() && roughness.IsConstant() ? aniso.value > 0 : false) {
        // aspect = sqrt(1 - 0.9 anisotropic); alpha_u = alpha / aspect, alpha_v = alpha * aspect.
        const double alpha = rough_value * rough_value;
        const double aspect = std::sqrt(1 - 0.9 * aniso.value);
        const usd_scene_import::OpenPbrRoughness a =
            usd_scene_import::OpenPbrRoughnessFromAlphas(alpha / aspect, alpha * aspect);
        p.SetFloat("specular_roughness", a.roughness);
        SetAnisotropy(a, &p);
      } else if (aniso.texture || (aniso.IsConstant() && aniso.value > 0)) {
        Drop(b, "anisotropy with a textured anisotropic or roughness value is not imported");
      }
    }
    // Dielectric reflectance at normal incidence is 0.08 * specular, or follows `eta`.
    if (eta.IsConstant()) {
      p.SetFloat("specular_ior", eta.value);
      if (specular.set) Note(b, "both eta and specular are given; eta is used");
    } else if (specular.IsConstant()) {
      const double f0 = std::clamp(0.08 * specular.value, 0.0, 0.99);
      const double s = std::sqrt(f0);
      p.SetFloat("specular_ior", (1 + s) / (1 - s));
    } else if (specular.texture || eta.texture) {
      Drop(b, "a textured specular or eta is not imported; an index of 1.5 is used");
    }
    if (spec_tint.set) {
      if (spec_tint.IsConstant() && base.IsConstant()) {
        if (spec_tint.value > 0)
          p.SetColor("specular_color", Mix3(Uniform(1), TintOf(base.value), spec_tint.value));
      } else {
        Drop(b, "spec_tint with a textured value or base_color is not imported");
      }
    }
    if (sheen.set && (sheen.texture || sheen.value > 0)) {
      Put(&p, "fuzz_weight", sheen);
      if (sheen_tint.set) {
        if (sheen_tint.IsConstant() && base.IsConstant())
          p.SetColor("fuzz_color", Mix3(Uniform(1), TintOf(base.value), sheen_tint.value));
        else
          Drop(b, "sheen_tint with a textured value or base_color is not imported");
      }
    }
    // Mitsuba adds its specular lobe to the diffuse lobe, which gives up
    // nothing for the light the specular lobe reflects; OpenPBR's specular
    // layer takes that light from the base, so base_color is raised by what
    // the layer takes, averaged over the hemisphere (principled only:
    // principledthin's diffuse goes to the thin-walled subsurface above).
    // base_color is also the metal's reflectance, so a constant metallic
    // lowers the factor; under a textured metallic the base is not raised.
    double specular_factor = 1;
    if (!thin && metallic.texture) {
      Note(b, "a textured metallic: the base colour is not raised for the light the specular "
              "layer takes");
    } else if (!thin) {
      const SurfaceInput* ior = p.Find("specular_ior");
      const double eta_m = ior && !ior->value.texture ? ior->value.constant[0] : 1.5;
      specular_factor = SpecularBaseFactor(1.0, eta_m, std::max(0.001, rough_value * rough_value),
                                           metallic.set ? metallic.value : 0.0);
    }
    // What the clearcoat takes from each pass through it (1 without one).
    double coat_factor = 1;
    if (clearcoat.set && (clearcoat.texture || clearcoat.value > 0)) {
      // Mitsuba weights the clearcoat lobe by 0.25 (its principled definition).
      // Its lobe falls toward grazing angles where a Fresnel coat rises, so it
      // is brighter head-on than 0.25 F0, but its hemispherical albedo is about
      // 0.25 of an IOR 1.5 coat's, which sets the brightness under broad light.
      if (clearcoat.texture)
        p.SetTexture("coat_weight", SurfaceInput::Type::kFloat,
                     BinaryTexture(Op::kMultiply, clearcoat.texture, ConstantFloat(0.25)));
      else
        p.SetFloat("coat_weight", 0.25 * clearcoat.value);
      p.SetFloat("coat_ior", 1.5);
      // Mitsuba adds the clearcoat lobe without darkening the base.
      p.SetFloat("coat_darkening", 0.0);
      // alpha = lerp(0.1, 0.001, gloss)
      const double g = gloss.set && !gloss.texture ? gloss.value : 0.0;
      const double coat_alpha = 0.1 * (1 - g) + 0.001 * g;
      if (gloss.texture)
        Drop(b, "a textured clearcoat_gloss is not imported");
      else
        p.SetFloat("coat_roughness", usd_scene_import::AlphaToRoughness(coat_alpha));
      // Mitsuba's lobe takes nothing from the base; OpenPBR's coat does, so the
      // base colour is raised by what the coat takes (and each refraction of
      // the transmission below).
      if (clearcoat.texture) {
        Note(b, "a textured clearcoat: the base colour is not raised for the light the coat takes");
      } else {
        coat_factor = ClearcoatBaseFactor(0.25 * clearcoat.value, 1.5, coat_alpha);
        // The specular layer keeps Mitsuba's index under the coat.
        const SurfaceInput* ior = p.Find("specular_ior");
        const SurfaceInput* weight = p.Find("specular_weight");
        if ((!ior || !ior->value.texture) && (!weight || !weight->value.texture)) {
          const CoatedSpecular cs =
              SpecularUnderCoat(ior ? ior->value.constant[0] : 1.5, 1.5, 0.25 * clearcoat.value);
          const double w0 = weight ? weight->value.constant[0] : 1.0;
          p.SetFloat("specular_ior", cs.ior);
          if (cs.weight != 1 || weight) p.SetFloat("specular_weight", w0 * cs.weight);
        }
      }
      Note(b, "the clearcoat of principled is mapped to OpenPBR's coat; its strength is an "
              "approximation");
    }
    // The base is raised for both layers above it; each refraction of the
    // transmission passes the coat but not the specular layer's reflection
    // (Mitsuba weights it by 1 - F as OpenPBR does), so it keeps coat_factor.
    if (const double base_factor = coat_factor * specular_factor; base_factor != 1) {
      if (base.texture) {
        p.SetTexture("base_color", SurfaceInput::Type::kColor,
                     TimesColor(base.texture, Uniform(base_factor)));
      } else {
        Vec3 c = base.value;
        for (double& x : c) x = std::clamp(x * base_factor, 0.0, 1.0);
        p.SetColor("base_color", c);
      }
    }
    if (spec_trans.set && (spec_trans.texture || spec_trans.value > 0)) {
      Put(&p, "transmission_weight", spec_trans);
      if (thin) {
        // principledthin tints the one pass through the sheet by base_color.
        Put(&p, "transmission_color", base);
      } else if (base.texture) {
        // principled tints each refraction by sqrt(base_color), so a closed
        // object shows base_color; OpenPBR's transmission_color tints each
        // pass the same way.
        TexturePtr root = BinaryTexture(Op::kPower,
                                        BinaryTexture(Op::kMax, base.texture, ConstantFloat(0)),
                                        ConstantFloat(0.5));
        if (coat_factor != 1) root = TimesColor(root, Uniform(coat_factor));
        p.SetTexture("transmission_color", SurfaceInput::Type::kColor, root);
      } else if (base.set) {
        Vec3 c{};
        for (size_t i = 0; i < 3; ++i)
          c[i] = std::clamp(std::sqrt(std::max(0.0, base.value[i])) * coat_factor, 0.0, 1.0);
        p.SetColor("transmission_color", c);
      }
    }
    if (flatness.set && (flatness.texture || flatness.value > 0))
      Drop(b, "flatness of the principled bsdf has no OpenPBR equivalent and is not imported");
  } else if (type == "phong" || type == "ward") {
    // Mitsuba 0.6's additive diffuse + glossy models, approximated by OpenPBR's
    // dielectric specular lobe over a diffuse base (see docs/materials.md).
    ColorInput diffuse, spec;
    if (!ReadColor(b, r, "diffuse_reflectance", &diffuse)) diffuse = Uniform(0.5);
    if (!ReadColor(b, r, "specular_reflectance", &spec)) spec = Uniform(0.2);
    double alpha_u = 0.1, alpha_v = 0.1;  // Beckmann slopes
    if (type == "phong") {
      FloatInput exponent;
      ReadFloat(b, r, "exponent", &exponent);
      double n = 30;
      if (exponent.texture) Drop(b, "a textured Phong exponent is not imported; 30 is used");
      else if (exponent.set && exponent.value >= 0) n = exponent.value;
      // Walter et al. 2007, "Microfacet Models for Refraction through Rough
      // Surfaces", eq. 30: alpha_p = 2 / alpha_b^2 - 2, so the Beckmann alpha
      // of a Phong exponent is sqrt(2 / (n + 2)); the GGX alpha is that over
      // kPhongGgxDivisor (below).
      alpha_u = alpha_v = std::sqrt(2.0 / (n + 2.0));
    } else {
      r->used.insert("variant");
      FloatInput alpha, au, av;
      ReadFloat(b, r, "alpha", &alpha);
      ReadFloat(b, r, "alpha_u", &au);
      ReadFloat(b, r, "alpha_v", &av);
      if (alpha.texture || au.texture || av.texture)
        Drop(b, "a textured Ward alpha is not imported; 0.1 is used");
      const double base_alpha = alpha.IsConstant() ? alpha.value : 0.1;
      // Ward's alpha is the RMS slope of its Gaussian lobe, as Beckmann's.
      alpha_u = au.IsConstant() ? au.value : base_alpha;
      alpha_v = av.IsConstant() ? av.value : base_alpha;
    }
    // Ward's lobe is a Beckmann distribution of half vectors. Phong's cos^n is
    // taken about the mirror direction, whose angle is twice the half vector's,
    // so a GGX alpha that fits its lobe is smaller than the Beckmann-to-GGX
    // step gives (a divisor of 1.8 over sqrt(2 / (n + 2)), against 1.1, minimises
    // the lobe error over exponents 5 to 1000 and incidence 0 to 60 degrees).
    constexpr double kPhongGgxDivisor = 1.8;
    const double gu = type == "phong" ? alpha_u / kPhongGgxDivisor : BeckmannToGgxAlpha(alpha_u);
    const double gv = type == "phong" ? alpha_v / kPhongGgxDivisor : BeckmannToGgxAlpha(alpha_v);
    const usd_scene_import::OpenPbrRoughness lobe =
        usd_scene_import::OpenPbrRoughnessFromAlphas(gu, gv);
    p.SetFloat("specular_roughness", lobe.roughness);
    SetAnisotropy(lobe, &p);
    // The glossy lobe's albedo at normal incidence is specular_reflectance:
    // its mean becomes the Fresnel F0 (an index of refraction), the
    // remaining tint the specular colour.
    Vec3 s = spec.IsConstant() ? spec.value : Uniform(0.2);
    if (spec.texture) Drop(b, "a textured specular_reflectance is not imported; 0.2 is used");
    const double mean = Mean(s);
    double eta = 1.5;
    if (!(mean > 0)) {
      p.SetFloat("specular_weight", 0.0);
    } else {
      const double f0 = std::min(mean, 0.95);
      const double root = std::sqrt(f0);
      eta = (1 + root) / (1 - root);
      p.SetFloat("specular_ior", eta);
      const Vec3 tint{std::min(1.0, s[0] / mean), std::min(1.0, s[1] / mean),
                      std::min(1.0, s[2] / mean)};
      if (!NearWhite(tint)) p.SetColor("specular_color", tint);
    }
    // The diffuse base is renormalised for the energy the specular layer
    // takes, so the diffuse albedo stays diffuse_reflectance.
    const double layer =
        mean > 0 ? usd_scene_import::OpenPbrDielectricAlbedo(eta, 0.5 * (gu + gv)) : 0.0;
    const double factor = layer < 1 ? 1.0 / (1.0 - layer) : 1.0;
    if (diffuse.texture) {
      p.SetTexture("base_color", SurfaceInput::Type::kColor,
                   TimesColor(diffuse.texture, Uniform(factor)));
    } else {
      Vec3 c = diffuse.value;
      for (double& x : c) x = std::clamp(x * factor, 0.0, 1.0);
      p.SetColor("base_color", c);
    }
    NoteOnce(b, type,
             "the \"" + type + "\" bsdf is approximated by OpenPBR's GGX specular layer over a "
             "diffuse base (roughness from the " +
                 (type == "phong" ? std::string("exponent") : std::string("alpha")) +
                 ", Fresnel instead of a constant specular reflectance)");
  } else if (type == "null") {
    p.SetFloat("geometry_opacity", 0.0);
  } else {
    return out;  // not a leaf type
  }

  // Properties that nothing above read.
  static const std::set<std::string> silent = {"id", "name"};
  size_t unused = 0;
  for (const auto& kv : b.props)
    if (!r->used.count(kv.first) && !silent.count(kv.first)) ++unused;
  for (const Element& c : b.children)
    if (c.tag == "texture" && !r->used.count(c.name)) ++unused;
  if (unused > 0)
    Drop(b, "a \"" + type + "\" bsdf has " + std::to_string(unused) +
                " propert" + (unused == 1 ? "y" : "ies") + " that " + (unused == 1 ? "is" : "are") +
                " not imported");

  out.surface = p;
  out.ok = true;
  return out;
}

MaterialReader::Resolved MaterialReader::Resolve(const Element& b, int depth) {
  auto cached = cache_.find(&b);
  if (cached != cache_.end()) return cached->second;
  if (depth > kMaxNesting || !in_progress_.insert(&b).second) {
    Drop(b, "bsdfs are nested too deeply or refer to themselves; the bsdf is dropped");
    return Resolved{};
  }
  Resolved out;
  const std::string& type = b.type;
  const std::vector<const Element*> nested = NestedBsdfs(b);
  Reading reading;
  reading.el = &b;

  auto inner_of = [&](bool required) {
    Resolved inner;
    if (nested.empty()) {
      if (required) Drop(b, "a \"" + type + "\" bsdf needs a nested bsdf and is dropped");
      return inner;
    }
    if (nested.size() > 1 && type != "twosided" && type != "blendbsdf")
      Note(b, "a \"" + type + "\" bsdf has more than one nested bsdf; the first is used");
    return Resolve(*nested[0], depth + 1);
  };

  if (type == "twosided") {
    out = inner_of(true);
    out.two_sided = true;
    if (nested.size() > 1)
      Note(b, "a twosided bsdf with a different bsdf for the back side is not supported; the "
              "front bsdf is used for both");
  } else if (type == "mask") {
    out = inner_of(true);
    FloatInput opacity;
    if (!ReadFloat(b, &reading, "opacity", &opacity)) opacity = 0.5;
    if (out.ok) {
      ForEachLeaf(&out.surface, [&](SurfaceSpec& p) {
        const SurfaceInput* current = p.Find("geometry_opacity");
        if (opacity.texture) {
          p.SetTexture("geometry_opacity", SurfaceInput::Type::kFloat, opacity.texture);
        } else if (current && !current->value.texture) {
          p.SetFloat("geometry_opacity", current->value.constant[0] * opacity.value);
        } else {
          p.SetFloat("geometry_opacity", opacity.value);
        }
      });
    }
  } else if (type == "bumpmap" || type == "normalmap") {
    out = inner_of(true);
    TexturePtr normal;
    if (type == "bumpmap") {
      const Element* tex = nullptr;
      for (const Element& c : b.children)
        if (c.tag == "texture") {
          tex = &c;
          break;
        }
      if (!tex) tex = TextureElement(b, "height");
      FloatInput scale;
      ReadFloat(b, &reading, "scale", &scale);
      TexturePtr height = tex ? BuildTexture(*tex, false, 0) : nullptr;
      // ForUvFrame divides by the length of the shape's surface per unit of st.
      if (height)
        normal = usd_scene_import::BumpTexture(
            height, kBumpSlopeToScale * (scale.set ? scale.value : 1.0));
    } else {
      const Element* tex = TextureElement(b, "normalmap");
      TexturePtr map = tex ? BuildTexture(*tex, false, 0) : nullptr;
      // The normal map is read as a vector: only a bitmap can be. Mitsuba's
      // frame is (dp/du, n x dp/du, n); MaterialX's bitangent follows +t,
      // which is the opposite direction on a shape whose st is reversed. That
      // is the case of Mitsuba's own rectangle; ForUvFrame sets it per shape.
      if (map && map->kind == TextureNode::Kind::kImage)
        normal = usd_scene_import::NormalMapTexture(
            ImageTexture(map->image, ImageChannels::kVector3), 1.0, /*flip_bitangent=*/true);
    }
    if (!normal) {
      if (out.ok) Drop(b, "the texture of a bump or normal map is missing or not supported; the "
                          "surface keeps its own normal");
    } else if (out.ok) {
      ForEachLeaf(&out.surface, [&](SurfaceSpec& p) {
        p.SetTexture("geometry_normal", SurfaceInput::Type::kVector3, normal);
      });
    }
  } else if (type == "blendbsdf") {
    Resolved a, c;
    if (nested.size() >= 2) {
      a = Resolve(*nested[0], depth + 1);
      c = Resolve(*nested[1], depth + 1);
    } else {
      Drop(b, "a blendbsdf needs two nested bsdfs and is dropped");
    }
    FloatInput weight;
    if (!ReadFloat(b, &reading, "weight", &weight)) weight = 0.5;
    out.two_sided = a.two_sided || c.two_sided;
    out.label = "blendbsdf";
    if (a.ok && c.ok) {
      auto mix = std::make_shared<SurfaceMix>();
      mix->bg = a.surface;
      mix->fg = c.surface;
      mix->amount.constant = {weight.value, 0, 0};
      mix->amount.texture = weight.texture;
      out.surface = SurfaceSpec();
      out.surface.mix = mix;
      out.ok = true;
    } else if (nested.size() >= 2) {
      Drop(b, "a blendbsdf with a nested bsdf that is not supported is dropped");
    }
  } else if (type == "coating" || type == "roughcoating") {
    out = inner_of(true);
    double int_ior = 1, ext = 1;
    ReadIor(b, &reading, "int_ior", kDefaultDielectricIor, &int_ior);
    ReadIor(b, &reading, "ext_ior", kDefaultExtIor, &ext);
    SurfaceSpec coat;  // its specular_roughness is the coat's, set by ReadRoughness
    double alpha = 0;
    if (type == "roughcoating")
      ReadRoughness(b, &reading, 0.1, true, &coat, &alpha);
    // The coat's absorption: exp(-sigma_a * thickness) on each pass, and OpenPBR's coat_color
    // is the square of the normal-incidence transmittance, exp(-2 sigma_a thickness).
    FloatInput thickness;
    ReadFloat(b, &reading, "thickness", &thickness);
    ColorInput sigma;
    ReadColor(b, &reading, "sigma_a", &sigma);
    Vec3 coat_color{1, 1, 1};
    reading.used.insert("distribution");
    if (sigma.texture) {
      Drop(b, "a textured sigma_a is not imported");
    } else if (sigma.set) {
      const double t = thickness.IsConstant() ? thickness.value : 1.0;
      Vec3 c{std::exp(-2 * sigma.value[0] * t), std::exp(-2 * sigma.value[1] * t),
             std::exp(-2 * sigma.value[2] * t)};
      coat_color = c;
    }
    ColorInput spec;
    if (ReadColor(b, &reading, "specular_reflectance", &spec) &&
        (spec.texture || !IsWhite(spec.value)))
      Drop(b, "specular_reflectance of a coating is not imported");
    if (out.ok) {
      const SurfaceInput* roughness = coat.Find("specular_roughness");
      const double coat_eta = int_ior / ext;
      bool textured = false;
      ForEachLeaf(&out.surface, [&](SurfaceSpec& p) {
        p.SetFloat("coat_weight", 1.0);
        p.SetFloat("coat_ior", coat_eta);
        // 0.6 evaluates the nested bsdf against air, while OpenPBR takes a
        // base index relative to the coat's.
        const SurfaceInput* weight = p.Find("specular_weight");
        const SurfaceInput* base_ior = p.Find("specular_ior");
        if (base_ior && !base_ior->value.texture && (!weight || weight->value.constant[0] > 0))
          p.SetFloat("specular_ior", base_ior->value.constant[0] * coat_eta);
        // 0.6 keeps no light that the coat's inside reflects back to the base;
        // OpenPBR's coat darkening returns it. The base is solved so that the
        // diffuse albedo is Mitsuba's (a metal or a transmissive base is not).
        const SurfaceInput* metal = p.Find("base_metalness");
        const SurfaceInput* trans = p.Find("transmission_weight");
        const SurfaceInput* base = p.Find("base_color");
        const bool solid = (!metal || (!metal->value.texture && metal->value.constant[0] <= 0)) &&
                           (!trans || (!trans->value.texture && trans->value.constant[0] <= 0));
        if (base && solid) {
          // OpenPBR blends the darkening toward its smooth-base value by the
          // base roughness, which a specular layer lowers. A textured specular
          // input keeps the rough-base value.
          const auto constant = [&](const char* name, double fallback, bool* known) {
            const SurfaceInput* in = p.Find(name);
            if (!in) return fallback;
            if (in->value.texture) *known = false;
            return in->value.constant[0];
          };
          bool known = true;
          const double sw = constant("specular_weight", 1.0, &known);
          const double si = constant("specular_ior", 1.5, &known);
          const double sr = constant("specular_roughness", 0.3, &known);
          const double rb =
              known ? CoatDarkeningBaseRoughness(sw, si, coat_eta, sr) : 1.0;
          if (base->value.texture) {
            textured = true;
            p.SetTexture("base_color", SurfaceInput::Type::kColor,
                         TimesColor(base->value.texture,
                                    Uniform(CoatedBaseColorFactor(coat_eta, alpha, rb))));
          } else {
            Vec3 c = base->value.constant;
            for (double& x : c) x = CoatedBaseColorFor(x, coat_eta, alpha, rb);
            p.SetColor("base_color", c);
          }
        }
        if (roughness && roughness->value.texture)
          p.SetTexture("coat_roughness", SurfaceInput::Type::kFloat, roughness->value.texture);
        else
          p.SetFloat("coat_roughness", roughness ? roughness->value.constant[0] : 0.0);
        if (!IsWhite(coat_color)) p.SetColor("coat_color", coat_color);
      });
      if (textured)
        Note(b, "a coating over a textured base colour: the albedo match uses a constant factor "
                "taken at a base colour of 0.5");
    }
  } else if (type == "diffuse" || type == "roughdiffuse" || type == "plastic" ||
             type == "roughplastic" || type == "dielectric" || type == "thindielectric" ||
             type == "roughdielectric" || type == "conductor" || type == "roughconductor" ||
             type == "principled" || type == "principledthin" || type == "phong" ||
             type == "ward" || type == "null") {
    out = ResolveLeaf(b, &reading);
  } else if (type == "measured") {
    out = ResolveMeasured(b);
  } else if (type == "measured_polarized") {
    Drop(b, "the \"measured_polarized\" bsdf is not supported: its polarimetric tables "
            "(Mueller matrices over half and difference angles) are not reduced to OpenPBR; "
            "the surface gets the default grey material");
  } else {
    const std::string quoted =
        KnownBsdfTypes().count(type) ? "the \"" + type + "\" bsdf" : "a bsdf of an unrecognised type";
    Drop(b, quoted + " is not supported; the surface gets the default grey material");
  }
  if (out.label.empty()) out.label = type;
  in_progress_.erase(&b);
  cache_[&b] = out;
  return out;
}

int MaterialReader::Register(const Resolved& r, const Element& top, const Element* medium,
                             const SurfaceSpec* surface) {
  // One material per bsdf element (and interior medium): shapes that share a
  // bsdf through <ref> share the material.
  const auto key = std::make_pair(&top, medium);
  auto found = index_by_element_.find(key);
  if (found != index_by_element_.end()) return found->second;
  MaterialDesc d;
  d.name = top.id.empty() ? r.label + "_" + std::to_string(counters_[r.label]++) : top.id;
  if (medium) d.name += "_" + (medium->id.empty() ? std::string("interior") : medium->id);
  d.surface = surface ? *surface : r.surface;
  materials_.push_back(std::move(d));
  index_by_element_[key] = static_cast<int>(materials_.size()) - 1;
  return index_by_element_[key];
}

bool MaterialReader::ReadMedium(const Element& m, usd_scene_import::OpenPbrInteriorMedium* out) {
  if (m.type != "homogeneous") {
    Drop(m, (m.type == "heterogeneous" ? std::string("a heterogeneous medium")
                                       : std::string("a medium that is not homogeneous")) +
                " is not imported");
    return false;
  }
  const WarnFn warn = Reporter();
  for (const Element& c : m.children)
    if (c.tag == "volume" || c.tag == "texture") {
      Drop(m, "a medium with a volume-valued coefficient is not imported");
      return false;
    }
  if (FindProp(m, "material")) {
    Drop(m, "a medium given by a named material preset is not imported");
    return false;
  }
  // Mitsuba 3: sigma_t (default 1) and albedo (default 0.75); Mitsuba 0.6
  // files may give sigma_a and sigma_s instead.
  Vec3 sigma_t = Uniform(1), albedo = Uniform(0.75);
  const bool has_as = FindProp(m, "sigma_a") || FindProp(m, "sigma_s");
  if (has_as) {
    Vec3 sa = Uniform(0), ss = Uniform(0);
    if (ReadRgbProperty(m, "sigma_a", warn, &sa, SpectrumUse::kReflectance) < 0 ||
        ReadRgbProperty(m, "sigma_s", warn, &ss, SpectrumUse::kReflectance) < 0)
      return false;
    for (int i = 0; i < 3; ++i) {
      sigma_t[i] = sa[i] + ss[i];
      albedo[i] = sigma_t[i] > 0 ? ss[i] / sigma_t[i] : 0.0;
    }
  } else {
    if (ReadRgbProperty(m, "sigma_t", warn, &sigma_t, SpectrumUse::kReflectance) < 0 ||
        ReadRgbProperty(m, "albedo", warn, &albedo, SpectrumUse::kReflectance) < 0)
      return false;
  }
  double scale = 1;
  if (const Value* v = FindProp(m, "scale")) {
    if ((v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) &&
        std::isfinite(v->number) && v->number >= 0)
      scale = v->number;
    else
      Drop(m, "the scale of a medium is not a non-negative number and 1 is used");
  }
  for (double& x : sigma_t) x *= scale;
  // The phase function: isotropic (the default) or Henyey-Greenstein.
  double g = 0;
  for (const Element& c : m.children) {
    if (c.tag != "phase") continue;
    if (c.type == "hg") {
      g = 0.8;  // Mitsuba's default
      if (const Value* v = FindProp(c, "g"))
        if (v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) g = v->number;
    } else if (c.type != "isotropic") {
      Drop(c, "a phase function other than isotropic or hg is imported as isotropic");
    }
    break;
  }
  *out = usd_scene_import::InteriorMediumFromExtinction(sigma_t, albedo, g);
  return true;
}

MaterialBinding MaterialReader::ForShape(const Element& shape, const Element* interior) {
  const Element* bsdf = nullptr;
  for (const Element& c : shape.children)
    if (c.tag == "bsdf") {
      bsdf = &c;
      break;
    }
  if (!bsdf) {
    for (const std::string& id : shape.refs) {
      auto it = by_id_.find(id);
      if (it != by_id_.end() && it->second->tag == "bsdf") {
        bsdf = it->second;
        break;
      }
    }
  }
  if (!bsdf) {
    for (const auto& kv : shape.props) {
      if (kv.second.kind != Value::Kind::kRef) continue;
      auto it = by_id_.find(kv.second.text);
      if (it != by_id_.end() && it->second->tag == "bsdf") {
        bsdf = it->second;
        break;
      }
    }
  }
  MaterialBinding binding;
  if (!bsdf) {
    if (interior)
      Drop(*interior, "an interior medium of a shape without a dielectric bsdf is not imported");
    return binding;
  }
  const Resolved r = Resolve(*bsdf, 0);
  binding.double_sided = r.two_sided;
  if (!r.ok) return binding;
  if (interior) {
    const bool dielectric =
        !r.surface.mix && (r.label == "dielectric" || r.label == "roughdielectric");
    usd_scene_import::OpenPbrInteriorMedium medium;
    if (!dielectric) {
      Drop(*interior, "an interior medium is imported only inside a dielectric or "
                      "roughdielectric bsdf; this one is not imported");
    } else if (ReadMedium(*interior, &medium)) {
      SurfaceSpec surface = r.surface;
      const SurfaceInput* tint = surface.Find("transmission_color");
      if (tint && medium.present)
        Note(*bsdf, "the specular_transmittance of a dielectric with an interior medium is "
                    "replaced by the medium's colour");
      usd_scene_import::ApplyInteriorMedium(medium, &surface);
      binding.material = Register(r, *bsdf, interior, &surface);
      binding.interior_applied = true;
      return binding;
    }
  }
  binding.material = Register(r, *bsdf);
  return binding;
}

namespace {

bool TextureUsesTexcoords(const usd_scene_import::TexturePtr& t, std::set<const void*>* seen) {
  if (!t || !seen->insert(t.get()).second) return false;
  using Kind = usd_scene_import::TextureNode::Kind;
  if (t->kind == Kind::kImage) return true;
  if (t->kind == Kind::kChecker &&
      t->projection.kind == usd_scene_import::TexcoordProjection::Kind::kUv)
    return true;
  for (const auto& input : t->inputs)
    if (TextureUsesTexcoords(input, seen)) return true;
  return false;
}

bool SpecUsesTexcoords(const usd_scene_import::SurfaceSpec& spec, std::set<const void*>* seen) {
  for (const auto& input : spec.inputs)
    if (TextureUsesTexcoords(input.value.texture, seen)) return true;
  if (TextureUsesTexcoords(spec.displacement, seen)) return true;
  if (spec.mix)
    return TextureUsesTexcoords(spec.mix->amount.texture, seen) ||
           SpecUsesTexcoords(spec.mix->bg, seen) || SpecUsesTexcoords(spec.mix->fg, seen);
  return false;
}

}  // namespace

bool TextureUsesTexcoords(const usd_scene_import::TexturePtr& texture) {
  std::set<const void*> seen;
  return TextureUsesTexcoords(texture, &seen);
}

namespace {

// Applies `fn` to every geometry_normal texture of `s`. A texture that several
// surfaces share stays shared.
void ReplaceNormalMaps(SurfaceSpec* s, const std::function<TexturePtr(const TextureNode&)>& fn) {
  std::map<const TextureNode*, TexturePtr> done;
  ForEachLeaf(s, [&](SurfaceSpec& p) {
    const SurfaceInput* in = p.Find("geometry_normal");
    if (!in || !in->value.texture) return;
    const TexturePtr from = in->value.texture;
    TexturePtr& to = done[from.get()];
    if (!to) to = fn(*from);
    p.SetTexture("geometry_normal", SurfaceInput::Type::kVector3, to);
  });
}

struct NormalMapKinds {
  bool normal = false, bump = false;
};

NormalMapKinds NormalMapsOf(SurfaceSpec surface) {
  NormalMapKinds kinds;
  ReplaceNormalMaps(&surface, [&](const TextureNode& t) {
    kinds.normal |= t.kind == TextureNode::Kind::kNormalMap;
    kinds.bump |= t.kind == TextureNode::Kind::kBump;
    return std::make_shared<TextureNode>(t);
  });
  return kinds;
}

bool SameStretch(double a, double b) {
  return std::max(a, b) <= kStretchTolerance * std::min(a, b);
}

}  // namespace

bool MaterialReader::HasNormalMaps(int index) const {
  if (index < 0 || index >= static_cast<int>(materials_.size())) return false;
  const NormalMapKinds kinds = NormalMapsOf(materials_[static_cast<size_t>(index)].surface);
  return kinds.normal || kinds.bump;
}

bool MaterialReader::HasNormalMap(int index) const {
  return HasNormalMaps(index) && NormalMapsOf(materials_[static_cast<size_t>(index)].surface).normal;
}

int MaterialReader::ForUvFrame(int index, const UvFrame& frame) {
  if (!frame.valid || !HasNormalMaps(index)) return index;
  const MaterialDesc base = materials_[static_cast<size_t>(index)];
  UvVariants& variants = uv_variants_[index];
  if (variants.made.empty()) variants.surface = base.surface;
  const NormalMapKinds kinds = NormalMapsOf(variants.surface);
  for (const auto& [made, at] : variants.made)
    if ((!kinds.normal || made.reversed == frame.reversed) &&
        (!kinds.bump || (SameStretch(made.stretch_s, frame.stretch_s) &&
                         SameStretch(made.stretch_t, frame.stretch_t))))
      return at;

  MaterialDesc d;
  d.name = base.name;
  d.surface = variants.surface;
  double stretch = frame.stretch_s;
  if (kinds.bump) {
    if (SameStretch(frame.stretch_s, frame.stretch_t))
      stretch = std::sqrt(frame.stretch_s * frame.stretch_t);
    else
      d.bump_aspect = frame.stretch_s / frame.stretch_t;
  }
  ReplaceNormalMaps(&d.surface, [&](const TextureNode& t) {
    auto node = std::make_shared<TextureNode>(t);
    if (t.kind == TextureNode::Kind::kNormalMap) node->flip_bitangent = frame.reversed;
    if (t.kind == TextureNode::Kind::kBump) node->scale = t.scale / stretch;
    return node;
  });
  int at = index;
  if (variants.made.empty()) {
    materials_[static_cast<size_t>(index)] = std::move(d);
  } else {
    d.name += "_uv_" + std::to_string(variants.made.size());
    at = static_cast<int>(materials_.size());
    materials_.push_back(std::move(d));
  }
  variants.made.emplace_back(frame, at);
  return at;
}

bool MaterialReader::UsesTexcoords(int index) const {
  if (index < 0 || index >= static_cast<int>(materials_.size())) return false;
  std::set<const void*> seen;
  return SpecUsesTexcoords(materials_[static_cast<size_t>(index)].surface, &seen);
}

}  // namespace usd_mitsuba
