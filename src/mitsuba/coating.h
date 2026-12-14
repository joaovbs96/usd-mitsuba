// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Matching the diffuse albedo of Mitsuba 0.6's `coating` and `roughcoating`
// over a diffuse base to OpenPBR's `base_color` under `coat_weight` 1. No
// OpenUSD here.
//
// 0.6's coating scales the nested bsdf, evaluated with the refracted
// directions, by (1 - F(wi)) (1 - F(wo)) / eta^2 and keeps no inter-reflection:
// light that the base sends back and that the interface reflects down again
// is lost (coating.cpp, eval()). A nested diffuse albedo R therefore shows
// R (1 - F(wi)) (1 - Fdr) / eta^2 beyond the interface's own reflection, and
// R (1 - Fdr)^2 / eta^2 averaged over the hemisphere (Fdr: the diffuse Fresnel
// reflectance seen from outside).
//
// OpenPBR darkens a base b under a coat by (1 - K) / (1 - b K), with
// K = 1 - (1 - F0) / eta^2, and the coat layer passes (1 - E) of the light in
// and out, so the hemisphere-averaged diffuse albedo is
// (1 - E) (1 - K) b / (1 - K b) (E: the coat's directional albedo averaged
// over the hemisphere, with the exact Fresnel reflectance of the coat's IOR as
// the OpenPBR specification has it, usd_scene_import::OpenPbrCoatAlbedo). The base_color that gives Mitsuba's albedo is solved
// here.

#ifndef USD_MITSUBA_COATING_H
#define USD_MITSUBA_COATING_H

namespace usd_mitsuba {

// Mitsuba 0.6's hemisphere-averaged diffuse albedo of a nested diffuse albedo
// `reflectance` under a coating of relative index `eta` (GGX `alpha` 0 when
// smooth), without the interface's own reflection: reflectance (1 - Fdr)^2 / eta^2.
double CoatingDiffuseAlbedo(double reflectance, double eta, double alpha);

// OpenPBR's hemisphere-averaged diffuse albedo of `base_color` under a coat of
// relative index `eta` and GGX `alpha` (coat_weight 1, coat_darkening 1).
// The specification blends the darkening coefficient between its smooth-base
// value, the coat's directional albedo K_s(mu), and its rough-base value K_r
// by the base roughness r_b (CoatDarkeningBaseRoughness):
// K = lerp(K_s, K_r, r_b). At r_b 1 the albedo is the closed form above.
double OpenPbrCoatedDiffuseAlbedo(double base_color, double eta, double alpha,
                                  double base_roughness = 1);

// The `base_color` whose OpenPBR albedo under the coat equals Mitsuba's for the
// nested albedo `reflectance`; `alpha` is the coat's GGX alpha (0 for
// `coating`). Clamped to [0, 1].
double CoatedBaseColorFor(double reflectance, double eta, double alpha,
                          double base_roughness = 1);

// For a textured nested reflectance the match is the constant factor
// CoatedBaseColorFor(0.5) / 0.5 (the solve is not linear).
double CoatedBaseColorFactor(double eta, double alpha, double base_roughness = 1);

// OpenPBR's base roughness estimate r_b for a dielectric base under a coat of
// weight 1: lerp(1, specular_roughness, clamp(specular_weight F0(eta_s))), with
// eta_s the specular index relative to the coat's (inverted below 1). A base
// without a specular layer (specular_weight 0) gives 1.
double CoatDarkeningBaseRoughness(double specular_weight, double specular_ior, double coat_ior,
                                  double specular_roughness);

// Mitsuba's principled clearcoat is a lobe added on top of the rest; the
// OpenPBR specification dims the base under a coat once, by
// (1 - coat_weight E) (E: the coat's hemispherical albedo, OpenPbrCoatAlbedo).
// The factor that restores the base is 1 / (1 - coat_weight E) (base_color is
// clamped to 1 by the caller).
double ClearcoatBaseFactor(double coat_weight, double eta, double alpha);

// Mitsuba's principled diffuse lobe is added to its specular lobe and gives up
// nothing for the light the specular lobe reflects; OpenPBR's specular layer
// over the diffuse base passes (1 - specular_weight E(mu)) of the light to the
// base (E(mu): the layer's directional albedo, OpenPbrCoatDirAlbedo, as the
// OpenPBR specification has it). Averaged over the hemisphere the base's
// albedo is (1 - specular_weight E) base_color (E: the hemispherical albedo,
// OpenPbrCoatAlbedo), so the factor that restores it is
// 1 / (1 - specular_weight E) (base_color is clamped to 1 by the caller).
// base_color is also the metal's reflectance at normal incidence, whose
// albedo rises about as fast as base_color: with `metallic` m the factor that
// restores the hemispherical albedo of the whole surface is
// 1 + (1 - m) w E / ((1 - m) (1 - w E) + m), 1 / (1 - w E) at m 0 and 1 at m 1.
// `eta` below 1 gives the same reflectance as 1 / eta; `eta` 1 gives 1.
double SpecularBaseFactor(double specular_weight, double eta, double alpha, double metallic = 0);

// OpenPBR evaluates the specular layer under a coat with the index
// eta_s = mix(specular_ior, max(specular_ior / coat_ior, coat_ior / specular_ior),
// coat_weight), while Mitsuba's principled specular keeps its index `eta` under
// the clearcoat. The specular_ior whose eta_s is `eta`, and the specular_weight
// (1, or below 1 where eta_s cannot be that low: specular_weight scales the
// reflectance at normal incidence, so the interface still reflects as `eta`;
// 0 at `eta` 1).
struct CoatedSpecular {
  double ior = 1.5;
  double weight = 1;
};
CoatedSpecular SpecularUnderCoat(double eta, double coat_ior, double coat_weight);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_COATING_H
