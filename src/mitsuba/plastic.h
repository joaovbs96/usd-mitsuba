// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Matching the diffuse albedo of Mitsuba's `plastic` and `roughplastic` to
// OpenPBR's `base_color`. No OpenUSD here.
//
// Mitsuba's plastic reflects a diffuse base R under a dielectric interface
// (docs: https://mitsuba.readthedocs.io/en/stable/src/generated/plugins_bsdfs.html#smooth-plastic-material-plastic):
//   f_diffuse = R / (1 - k Fdr_int) * t(cos_i) t(cos_o) / eta^2 * cos_o / pi
// (k = R when `nonlinear`, else 1), so its diffuse albedo under diffuse light is
//   R / (1 - k Fdr_int) * T^2 / eta^2.
// t is the energy transmitted into the plastic at the given cosine, T its
// cosine-weighted average and Fdr_int the cosine-weighted reflectance of the
// interface seen from inside. The smooth `plastic` uses 1 - Fresnel for t and
// Mitsuba's fit of the diffuse Fresnel reflectance for Fdr_int. `roughplastic`
// tabulates both for its microfacet interface (single scattering with Smith
// shadowing, so light that a microfacet sends into another is lost): at alpha
// 0.2 its Fdr_int is 0.49 instead of 0.59, and the diffuse albedo about a fifth
// lower than the smooth one. OpenPBR's dielectric base is weighted by one minus
// the albedo of its specular layer, so the base_color that gives the same total
// diffuse albedo is solved for here, per channel.

#ifndef USD_MITSUBA_PLASTIC_H
#define USD_MITSUBA_PLASTIC_H

#include "usd_scene_import/io/math.h"

namespace usd_mitsuba {

// Mitsuba's fit of the diffuse Fresnel reflectance for a relative index of
// refraction `eta` (render/fresnel.h).
double FresnelDiffuseReflectance(double eta);

// The interface of a Mitsuba plastic: smooth (`alpha` 0) or a microfacet
// interface with Mitsuba's alpha and distribution.
struct PlasticInterface {
  double eta = 1.49;
  double alpha = 0;
  bool beckmann = false;
};

// The interface terms of the diffuse albedo.
struct PlasticInterfaceTerms {
  double transmittance = 1;  // T: cosine-weighted energy transmitted from outside
  double fdr_int = 0;        // Fdr_int: cosine-weighted reflectance seen from inside
};
PlasticInterfaceTerms PlasticTermsFor(const PlasticInterface& interface);

// The energy that a microfacet interface reflects and transmits for light
// arriving at the cosine `cos_i` (eta = far side over near side), single
// scattering with Mitsuba's separable Smith shadowing.
struct MicrofacetEnergy {
  double reflected = 0;
  double transmitted = 0;
};
MicrofacetEnergy RoughDielectricEnergy(double cos_i, double eta, double alpha, bool beckmann);

struct PlasticBaseColor {
  usd_scene_import::Vec3 color{0, 0, 0};
  int clamped = 0;  // channels that needed an albedo outside [0, 1]
};

// The `base_color` for a Mitsuba `diffuse_reflectance` of `rgb` under the
// interface `mitsuba`, rendered with OpenPBR's specular layer of GGX alpha
// `openpbr_alpha`, clamped to [0, 1].
PlasticBaseColor PlasticBaseColorFor(const usd_scene_import::Vec3& rgb,
                                     const PlasticInterface& mitsuba, double openpbr_alpha,
                                     bool nonlinear);

// For a textured reflectance of a linear plastic the match is a constant
// factor: base_color = R * PlasticLinearFactor(mitsuba, openpbr_alpha).
double PlasticLinearFactor(const PlasticInterface& mitsuba, double openpbr_alpha);

// For a textured reflectance of a nonlinear plastic the match is the same
// rational function of each texel as for a constant, rewritten with two
// constants: base_color = R / (offset - slope R) before the clamp to [0, 1]
// (offset = 1 / scale, slope = Fdr_int / scale, where scale is the factor
// R / (1 - R Fdr_int) is multiplied by).
struct PlasticNonlinearTerms {
  double offset = 1;
  double slope = 0;
};
PlasticNonlinearTerms PlasticNonlinearTermsFor(const PlasticInterface& mitsuba,
                                               double openpbr_alpha);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_PLASTIC_H
