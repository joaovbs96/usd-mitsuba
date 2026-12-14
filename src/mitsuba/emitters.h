// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Mitsuba emitters to light descriptions. No OpenUSD here.
//
// Conventions (docs: https://mitsuba.readthedocs.io/en/stable/src/generated/plugins_emitters.html):
//   area         radiance, on the outside of a shape: becomes an emissive material
//   point, spot  radiant intensity
//   directional  irradiance on a surface facing the light
//   constant, envmap  radiance
// Values are linear RGB. Spectra are reduced to RGB.

#ifndef USD_MITSUBA_EMITTERS_H
#define USD_MITSUBA_EMITTERS_H

#include <functional>
#include <string>

#include "mitsuba/scene.h"
#include "mitsuba/tree.h"

namespace usd_mitsuba {

// Reports a message about an element. Called as a function for what is
// dropped, not supported or not valid (invalidValues=refuse refuses the file);
// `approximate` is for what is converted approximately or takes a default
// (recorded, never refuses).
struct WarnFn {
  std::function<void(const Element&, const std::string&)> drop, approximate;
  void operator()(const Element& el, const std::string& message) const { drop(el, message); }
};

// The sun's irradiance and the sky's radiance used for the approximated
// sun and sky emitters. Mitsuba's absolute values are spectral and
// physically based; these only give a plausible clear-sky look.
constexpr double kSunIrradiance = 3.0;
constexpr usd_scene_import::Vec3 kSkyRadiance{0.25, 0.35, 0.5};

// How Mitsuba's RGB variants turn a `spectrum` into RGB: inside an emitter
// the spectrum is radiance seen directly (a uniform value v is equal-energy
// white of luminance v, v (1.2048, 0.9483, 0.9089) in linear Rec. 709);
// elsewhere it is a reflectance under D65 (a uniform value stays grey).
enum class SpectrumUse { kEmission, kReflectance };

// A spectrum-valued property as linear RGB: `rgb`, `srgb` (gamma encoded),
// a number (uniform), `spectrum` (a number, or "wavelength:value" pairs, as
// `use` says) or `blackbody` (luminance 1, times its scale). Result: 1 read,
// 0 absent, -1 present but unusable (a warning was given).
int ReadRgbProperty(const Element& el, const char* name, const WarnFn& warn,
                    usd_scene_import::Vec3* rgb, SpectrumUse use);

// The radiance of an `area` emitter (a child of a shape). False, with a
// warning, when it has none that can be used.
bool ReadAreaRadiance(const Element& emitter, const WarnFn& warn, usd_scene_import::Vec3* radiance);

// A top-level emitter. Appends to `lights` zero lights (dropped, with a
// warning), one, or two (the sun and the sky of `sunsky`). The folders of
// `tree` resolve the `filename` of an envmap.
void InterpretEmitter(const Element& el, const SceneTree& tree, const WarnFn& warn,
                      std::vector<LightDesc>* lights);

// The asset path to author for a file name that an element in `tree` refers to:
// as written for the root file, relative to the root folder for an include.
std::string AssetPathFor(const Element& el, const SceneTree& tree, const std::string& name);

// True for the 8-bit image formats whose values are sRGB encoded (png, jpg,
// tga, bmp).
bool HasLdrExtension(const std::string& name);

// A spectrum text ("400", "400:0.1, 700:0.2"): false for anything else
// (a file name, malformed pairs).
bool ParseSpectrumText(const std::string& text, std::vector<double>* wavelengths,
                       std::vector<double>* values);

// `#rrggbb` as linear RGB (the digits are sRGB encoded).
bool ParseHexColor(const std::string& text, usd_scene_import::Vec3* linear);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_EMITTERS_H
