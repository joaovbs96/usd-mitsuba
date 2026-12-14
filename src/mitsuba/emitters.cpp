// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/emitters.h"
#include "mitsuba/exr_space.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <set>

#include "usd_scene_import/io/radiometry.h"
#include "usd_scene_import/io/spectrum_uplift.h"
#include "usd_scene_import/io/number.h"
#include "usd_scene_import/io/problems.h"

namespace usd_mitsuba {

namespace {

namespace fs = std::filesystem;
using usd_scene_import::Mat4;
using usd_scene_import::Vec3;

// Emitter types Mitsuba defines; only these are quoted in messages.
const std::set<std::string>& KnownEmitterTypes() {
  static const std::set<std::string> s = {
      "area",     "point",          "spot",          "directional", "constant", "envmap",
      "sunsky",   "sun",            "sky",           "projector",   "directionalarea",
      "collimated", "timed_sunsky", "sunsky_timed"};
  return s;
}

std::string Quoted(const std::string& type) {
  return KnownEmitterTypes().count(type) ? "\"" + type + "\"" : "an unrecognised";
}

double NumberOr(const Element& el, const char* name, double fallback, const WarnFn& warn) {
  const Value* v = FindProp(el, name);
  if (!v) return fallback;
  if ((v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) &&
      std::isfinite(v->number))
    return v->number;
  warn(el, "a property that should be a number has another type or value and is ignored");
  return fallback;
}

Mat4 ToWorldOf(const Element& el, const WarnFn& warn) {
  const Value* v = FindProp(el, "to_world");
  if (!v) return usd_scene_import::Mat4Identity();
  if (v->kind == Value::Kind::kTransform) return v->matrix;
  warn(el, "to_world is not a transform and is ignored");
  return usd_scene_import::Mat4Identity();
}

Vec3 Scaled(const Vec3& v, double s) { return {v[0] * s, v[1] * s, v[2] * s}; }

bool Finite(const Vec3& v) {
  return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// Translation of a placement: point lights have no orientation.
Mat4 TranslationOf(const Mat4& m) {
  return usd_scene_import::TranslateMatrix(m[12], m[13], m[14]);
}

// A tabulated or flat spectrum value as RGB, as Mitsuba's RGB variants
// convert it (see SpectrumUse).
bool SpectrumValueToRgb(const Element& el, const Value& v, const WarnFn& warn, SpectrumUse use,
                        Vec3* rgb) {
  std::vector<double> w, x;
  if (!ParseSpectrumText(v.text, &w, &x)) {
    warn(el, "a spectrum that is a file or cannot be read is not supported");
    return false;
  }
  if (w.empty()) {  // one value: uniform
    if (use == SpectrumUse::kEmission)
      *rgb = usd_scene_import::XyzToLinearSrgbClamped({x[0], x[0], x[0]});
    else
      *rgb = {x[0], x[0], x[0]};
    return true;
  }
  // Mitsuba spectra are zero outside their samples.
  usd_scene_import::Xyz xyz;
  bool valid = usd_scene_import::SpectrumToXyz(w, x, usd_scene_import::SpectrumEdge::kZero, &xyz);
  if (!valid) {
    warn(el, "a tabulated spectrum is not valid (it needs two or more sorted wavelengths and "
             "non-negative values)");
    return false;
  }
  if (use == SpectrumUse::kEmission) {
    *rgb = usd_scene_import::XyzToLinearSrgbClamped(xyz);
  } else {
    const Vec3 c = usd_scene_import::ReflectanceToLinearSrgb([&](double l) {
      if (l < w.front() || l > w.back()) return 0.0;
      const size_t i = static_cast<size_t>(
          std::upper_bound(w.begin(), w.end(), l) - w.begin());
      if (i >= w.size()) return x.back();
      const double t = (l - w[i - 1]) / (w[i] - w[i - 1]);
      return x[i - 1] + t * (x[i] - x[i - 1]);
    });
    *rgb = {std::max(0.0, c[0]), std::max(0.0, c[1]), std::max(0.0, c[2])};
  }
  warn.approximate(el, "a tabulated spectrum is reduced to RGB, which is an approximation");
  return true;
}

// The path to author for an envmap file name: as written when the element is
// in the root file, relative to the root folder when it comes from an include.
// A file that is not next to the element's own file but in a folder of its
// search path (an include's parent, a <path>) is found there when it exists.
std::string AssetPathForImpl(const Element& el, const SceneTree& tree, const std::string& name) {
  const fs::path given = fs::u8path(name);
  if (given.is_absolute() || el.file < 0 || static_cast<size_t>(el.file) >= tree.file_dirs.size() ||
      tree.file_dirs[0].empty() || tree.file_dirs[static_cast<size_t>(el.file)].empty())
    return given.lexically_normal().generic_u8string();
  const std::vector<std::string>& dirs = tree.file_dirs[static_cast<size_t>(el.file)];
  fs::path dir = fs::u8path(dirs[0]);
  for (const std::string& candidate : dirs) {
    std::error_code ec;
    if (fs::exists(fs::u8path(candidate) / given, ec)) {
      dir = fs::u8path(candidate);
      break;
    }
  }
  if (el.file == 0 && dir == fs::u8path(dirs[0])) return given.lexically_normal().generic_u8string();
  const fs::path root = fs::u8path(tree.file_dirs[0][0]);
  fs::path rel = (dir / given).lexically_normal().lexically_relative(root.lexically_normal());
  if (rel.empty()) rel = (dir / given).lexically_normal();
  return rel.generic_u8string();
}

bool HasLdrExtensionImpl(const std::string& name) {
  std::string ext = fs::u8path(name).extension().u8string();
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

void AddDome(std::vector<LightDesc>* lights, const Element& el, const Vec3& radiance,
             const Mat4& local, const std::string& texture, const std::string& suffix = "") {
  LightDesc d;
  d.kind = LightDesc::Kind::kDome;
  // The sun and the sky of one sunsky emitter get names of their own.
  d.id = el.id.empty() || suffix.empty() ? el.id : el.id + "_" + suffix;
  d.type = suffix.empty() ? el.type : suffix;
  d.line = el.line;
  d.local = local;
  d.radiance = radiance;
  d.texture = texture;
  lights->push_back(std::move(d));
}

// The sun and the sky of `sunsky` (3.x) and of the `sun` and `sky` emitters
// of 0.5/0.6.
void InterpretSunSky(const Element& el, const WarnFn& warn, std::vector<LightDesc>* lights) {
  const bool want_sun = el.type != "sky", want_sky = el.type != "sun";
  const double scale = NumberOr(el, "scale", 1.0, warn);
  const double sun_scale = scale * NumberOr(el, "sun_scale", 1.0, warn);
  const double sky_scale = scale * NumberOr(el, "sky_scale", 1.0, warn);
  warn.approximate(el, "the sun and sky emitter is approximated: a distant light for the sun "
                       "and a uniform dome light for the sky, with fixed plausible values "
                       "rather than the physical sky model");
  if (want_sun && sun_scale > 0) {
    const Value* d = FindProp(el, "sun_direction");
    if (!d || (d->kind != Value::Kind::kVector && d->kind != Value::Kind::kPoint)) {
      warn(el, "the sun has no sun_direction (a position from date, time and location is not "
               "computed) and is dropped");
    } else {
      Mat4 frame;
      const Vec3 dir = usd_scene_import::TransformDirection(ToWorldOf(el, warn), d->vec);
      if (!usd_scene_import::MitsubaLookAt({0, 0, 0}, dir, nullptr, &frame)) {
        warn(el, "sun_direction has no length and the sun is dropped");
      } else {
        // The frame's +Z points to the sun, so the USD light (which shines
        // along -Z) shines away from it.
        LightDesc l;
        l.kind = LightDesc::Kind::kDirectional;
        l.id = el.id.empty() ? el.id : el.id + "_sun";
        l.type = "sun";
        l.line = el.line;
        l.local = frame;
        l.radiance = Scaled({1, 1, 1}, kSunIrradiance * sun_scale);
        lights->push_back(std::move(l));
      }
    }
  }
  if (want_sky && sky_scale > 0)
    AddDome(lights, el, Scaled(kSkyRadiance, sky_scale), usd_scene_import::Mat4Identity(), "", "sky");
}

}  // namespace

bool ParseSpectrumText(const std::string& text, std::vector<double>* wavelengths,
                       std::vector<double>* values) {
  wavelengths->clear();
  values->clear();
  std::vector<std::string> tokens;
  std::string cur;
  for (char c : text) {
    if (c == ',' || std::isspace(static_cast<unsigned char>(c))) {
      if (!cur.empty()) tokens.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) tokens.push_back(cur);
  if (tokens.empty()) return false;
  auto number = [](const std::string& t, double* out) {
    size_t used = 0;
    return usd_scene_import::ParseCNumber(t, out, &used) && used == t.size();
  };
  if (tokens.size() == 1 && tokens[0].find(':') == std::string::npos) {
    double v = 0;
    if (!number(tokens[0], &v) || !std::isfinite(v) || v < 0) return false;
    values->push_back(v);
    return true;
  }
  for (const std::string& t : tokens) {
    const size_t colon = t.find(':');
    double w = 0, v = 0;
    if (colon == std::string::npos || !number(t.substr(0, colon), &w) ||
        !number(t.substr(colon + 1), &v) || !std::isfinite(w) || !std::isfinite(v) || v < 0) {
      wavelengths->clear();
      values->clear();
      return false;
    }
    wavelengths->push_back(w);
    values->push_back(v);
  }
  return true;
}

bool ParseHexColor(const std::string& text, Vec3* linear) {
  if (text.size() != 7 || text[0] != '#') return false;
  Vec3 s{};
  for (size_t i = 0; i < 3; ++i) {
    int v = 0;
    for (size_t k = 0; k < 2; ++k) {
      const char c = text[1 + 2 * i + k];
      int d;
      if (c >= '0' && c <= '9') d = c - '0';
      else if (c >= 'a' && c <= 'f') d = 10 + c - 'a';
      else if (c >= 'A' && c <= 'F') d = 10 + c - 'A';
      else return false;
      v = v * 16 + d;
    }
    s[i] = v / 255.0;
  }
  *linear = usd_scene_import::SrgbToLinear(s);
  return true;
}

int ReadRgbProperty(const Element& el, const char* name, const WarnFn& warn, Vec3* rgb,
                    SpectrumUse use) {
  const Value* v = FindProp(el, name);
  if (!v) return 0;
  switch (v->kind) {
    case Value::Kind::kRgb:
      *rgb = v->srgb ? usd_scene_import::SrgbToLinear(v->vec) : v->vec;
      break;
    case Value::Kind::kFloat:
    case Value::Kind::kInteger:
      *rgb = {v->number, v->number, v->number};
      break;
    case Value::Kind::kSpectrum:
      if (!SpectrumValueToRgb(el, *v, warn, use, rgb)) return -1;
      break;
    case Value::Kind::kBlackbody: {
      // The colour has luminance 1 after clamping to the gamut.
      Vec3 c{};
      usd_scene_import::Xyz xyz;
      const bool in_range = v->number >= 1000 && v->number <= 40000;
      if (in_range && usd_scene_import::BlackbodyXyz(v->number, &xyz))
        c = usd_scene_import::XyzToLinearSrgbClamped(xyz);
      if (!in_range || !usd_scene_import::NormalizeLuminance(&c)) {
        warn(el, "a blackbody temperature is outside 1000 to 40000 K and is not used");
        return -1;
      }
      // Mitsuba defines the magnitude in physical units; here it is a colour at
      // luminance 1 times the scale.
      *rgb = Scaled(c, std::isfinite(v->vec[0]) ? v->vec[0] : 1.0);
      warn.approximate(el, "a blackbody spectrum is reduced to its colour at luminance 1 times "
                           "its scale, which is an approximation");
      break;
    }
    case Value::Kind::kString:
      if (!ParseHexColor(v->text, rgb)) {
        warn(el, "a colour that is not numbers or #rrggbb is not supported");
        return -1;
      }
      break;
    default:
      warn(el, "a radiometric property has a type that cannot be read as a colour");
      return -1;
  }
  if (!Finite(*rgb) || (*rgb)[0] < 0 || (*rgb)[1] < 0 || (*rgb)[2] < 0) {
    warn(el, "a radiometric value is negative or not finite and is not used");
    return -1;
  }
  return 1;
}

bool ReadAreaRadiance(const Element& emitter, const WarnFn& warn, Vec3* radiance) {
  for (const Element& c : emitter.children)
    if (c.tag == "texture") {
      warn(emitter, "an area emitter with a textured radiance is not supported and is dropped");
      return false;
    }
  const int r = ReadRgbProperty(emitter, "radiance", warn, radiance, SpectrumUse::kEmission);
  if (r == 0) {
    // Mitsuba's default radiance is 1.
    *radiance = {1, 1, 1};
    warn.approximate(emitter, "an area emitter has no radiance and 1 is used, as in Mitsuba");
    return true;
  }
  return r > 0;
}

void InterpretEmitter(const Element& el, const SceneTree& tree, const WarnFn& warn,
                      std::vector<LightDesc>* lights) {
  const std::string& t = el.type;
  // Missing intensities: Mitsuba uses 1 (the documentation names only the
  // spot light's); 1 is used and said.
  auto value = [&](const char* name, Vec3* rgb) {
    const int r = ReadRgbProperty(el, name, warn, rgb, SpectrumUse::kEmission);
    if (r == 0) {
      *rgb = {1, 1, 1};
      warn.approximate(el, std::string("the emitter has no ") + name + " and 1 is used");
    }
    return r >= 0;
  };

  if (t == "constant") {
    Vec3 rgb{};
    if (!value("radiance", &rgb)) return;
    AddDome(lights, el, rgb, usd_scene_import::Mat4Identity(), "");
  } else if (t == "envmap") {
    const Value* f = FindProp(el, "filename");
    if (!f || f->kind != Value::Kind::kString || f->text.empty()) {
      warn(el, "an envmap without a filename (a bitmap or data tensor) is not supported and is "
               "dropped");
      return;
    }
    const double scale = NumberOr(el, "scale", 1.0, warn);
    if (!(scale >= 0)) {
      warn(el, "an envmap scale that is negative is not used and the envmap is dropped");
      return;
    }
    bool mirrored = false;
    Mat4 frame = usd_scene_import::LightFrame(ToWorldOf(el, warn), false, &mirrored);
    frame[12] = frame[13] = frame[14] = 0;  // an environment has no position
    if (mirrored) warn(el, "the envmap's to_world mirrors the environment; it is authored unmirrored");
    if (HasLdrExtensionImpl(f->text))
      warn.approximate(el, "an 8-bit envmap image is read as linear by UsdLux hosts, while "
                           "Mitsuba decodes sRGB; use an EXR or HDR image for the same values");
    AddDome(lights, el, {scale, scale, scale}, frame, AssetPathForImpl(el, tree, f->text));
    // Mitsuba converts an EXR whose chromaticities are not Rec. 709 to Rec. 709
    // when it loads it. The file is not rewritten: the light's texture carries
    // the colour space as a tag instead.
    const ExrSpace space = ExrSpaceOf(el, tree, f->text);
    if (space.kind == ExrSpace::Kind::kTagged) {
      lights->back().texture_color_space = space.tag;
      warn.approximate(el, "the envmap EXR has chromaticities other than Rec. 709 and the "
                           "texture is tagged " + space.tag +
                               "; Mitsuba converts without a white point adaptation, the "
                               "renderer's conversion of the tag may adapt");
    } else if (space.kind == ExrSpace::Kind::kXyz) {
      warn.approximate(el, "the envmap EXR holds XYZ values, which Mitsuba converts to RGB; "
                           "they are read as Rec. 709 here");
    } else if (space.kind == ExrSpace::Kind::kUnknown) {
      warn.approximate(el, "the envmap EXR has chromaticities that no colour space tag "
                           "expresses; they are ignored and the image is read as Rec. 709");
    }
  } else if (t == "point" || t == "spot") {
    Vec3 rgb{};
    if (t == "point") {
      if (!value("intensity", &rgb)) return;
    } else {
      const int r = ReadRgbProperty(el, "intensity", warn, &rgb, SpectrumUse::kEmission);
      if (r < 0) return;
      if (r == 0) rgb = {1, 1, 1};
    }
    LightDesc l;
    l.id = el.id;
    l.type = t;
    l.line = el.line;
    l.radiance = rgb;
    const Value* position = FindProp(el, "position");
    if (position && position->kind != Value::Kind::kPoint && position->kind != Value::Kind::kVector)
      position = nullptr;
    if (position && FindProp(el, "to_world"))
      warn(el, "both position and to_world are given; position is used");
    if (t == "point") {
      l.kind = LightDesc::Kind::kPoint;
      l.local = position ? usd_scene_import::TranslateMatrix(position->vec[0], position->vec[1],
                                                             position->vec[2])
                         : TranslationOf(ToWorldOf(el, warn));
    } else {
      l.kind = LightDesc::Kind::kSpot;
      Mat4 m = ToWorldOf(el, warn);
      if (position) {
        m[12] = position->vec[0];
        m[13] = position->vec[1];
        m[14] = position->vec[2];
      }
      l.local = usd_scene_import::LightFrame(m, true);
      l.cutoff_angle = NumberOr(el, "cutoff_angle", 20.0, warn);
      if (!(l.cutoff_angle > 0 && l.cutoff_angle <= 180)) {
        warn(el, "a spot cutoff_angle outside (0, 180] degrees is not used; 20 is used");
        l.cutoff_angle = 20;
      }
      l.beam_width = NumberOr(el, "beam_width", l.cutoff_angle * 3.0 / 4.0, warn);
      l.beam_width = std::clamp(l.beam_width, 0.0, l.cutoff_angle);
      if (FindProp(el, "texture") || [&] {
            for (const Element& c : el.children)
              if (c.tag == "texture") return true;
            return false;
          }())
        warn(el, "a projected texture on a spot light is not supported and is ignored");
    }
    lights->push_back(std::move(l));
  } else if (t == "directional") {
    Vec3 rgb{};
    if (!value("irradiance", &rgb)) return;
    Mat4 frame;
    const Value* d = FindProp(el, "direction");
    if (d && (d->kind == Value::Kind::kVector || d->kind == Value::Kind::kPoint)) {
      if (FindProp(el, "to_world")) warn(el, "both direction and to_world are given; direction is used");
      Mat4 look;
      if (!usd_scene_import::MitsubaLookAt({0, 0, 0}, d->vec, nullptr, &look)) {
        warn(el, "a directional light with a direction of no length is dropped");
        return;
      }
      frame = usd_scene_import::LightFrame(look, true);
    } else {
      frame = usd_scene_import::LightFrame(ToWorldOf(el, warn), true);
    }
    frame[12] = frame[13] = frame[14] = 0;
    LightDesc l;
    l.kind = LightDesc::Kind::kDirectional;
    l.id = el.id;
    l.type = t;
    l.line = el.line;
    l.local = frame;
    l.radiance = rgb;
    lights->push_back(std::move(l));
  } else if (t == "sunsky" || t == "sun" || t == "sky") {
    InterpretSunSky(el, warn, lights);
  } else if (t == "area") {
    warn(el, "an area emitter outside a shape is not valid and is dropped");
  } else if (t == "projector") {
    warn(el, "a \"projector\" emitter is not supported and is dropped");
  } else {
    warn(el, Quoted(t) + " emitter type is not supported and is dropped");
  }
}

std::string AssetPathFor(const Element& el, const SceneTree& tree, const std::string& name) {
  return AssetPathForImpl(el, tree, name);
}

bool HasLdrExtension(const std::string& name) { return HasLdrExtensionImpl(name); }

}  // namespace usd_mitsuba
