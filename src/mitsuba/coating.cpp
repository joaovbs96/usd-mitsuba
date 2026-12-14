// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/coating.h"

#include <algorithm>
#include <cmath>

#include "usd_scene_import/io/microfacet.h"

namespace usd_mitsuba {

namespace {

// Diffuse Fresnel reflectance seen from outside: 1 - the cosine-weighted
// average of the transmitted fraction.
double ExteriorDiffuseFresnel(double eta) {
  const int n = 1024;
  double transmitted = 0;
  for (int i = 0; i < n; ++i) {
    const double mu = (i + 0.5) / n;
    transmitted += (1 - usd_scene_import::DielectricFresnel(mu, eta)) * 2 * mu;
  }
  return 1 - transmitted / n;
}

double InternalReflection(double eta) {  // OpenPBR's K
  const double f0 = std::pow((eta - 1) / (eta + 1), 2);
  return 1 - (1 - f0) / (eta * eta);
}

}  // namespace

// Mitsuba's interface reflection averaged over the hemisphere: the exact smooth
// Fresnel average, plus what a rough GGX interface with the exact Fresnel
// reflectance adds over a smooth one (a roughcoating's own albedo is not
// integrated).
static double MitsubaFdr(double eta, double alpha) {
  const double rough = usd_scene_import::OpenPbrCoatAlbedo(eta, alpha) -
                       usd_scene_import::OpenPbrCoatAlbedo(eta, 0);
  return std::clamp(ExteriorDiffuseFresnel(eta) + rough, 0.0, 1.0);
}

double CoatingDiffuseAlbedo(double reflectance, double eta, double alpha) {
  const double t = 1 - MitsubaFdr(eta, alpha);
  return reflectance * t * t / (eta * eta);
}

namespace {

// OpenPBR's hemisphere-averaged diffuse albedo under the coat with the
// darkening coefficient blended by the base roughness r_b,
// K(mu) = lerp(K_s(mu), K_r, r_b), K_s(mu) the coat's directional albedo:
// the cosine-weighted average of (1 - E(mu)) (1 - K(mu)) b / (1 - K(mu) b).
// The directional albedos are taken once per (eta, alpha).
struct BlendedDarkening {
  static constexpr int kN = 64;
  double e[kN];  // E(mu) at cosine-distributed mu
  double kr;
  double rb;
  BlendedDarkening(double eta, double alpha, double base_roughness)
      : kr(InternalReflection(eta)), rb(std::clamp(base_roughness, 0.0, 1.0)) {
    for (int i = 0; i < kN; ++i)
      e[i] = usd_scene_import::OpenPbrCoatDirAlbedo(std::sqrt((i + 0.5) / kN), eta, alpha);
  }
  double Albedo(double b) const {
    double sum = 0;
    for (int i = 0; i < kN; ++i) {
      const double k = std::clamp(e[i] + (kr - e[i]) * rb, 0.0, 0.9999);
      sum += (1 - e[i]) * (1 - k) * b / (1 - k * b);
    }
    return sum / kN;
  }
};

}  // namespace

double OpenPbrCoatedDiffuseAlbedo(double base_color, double eta, double alpha,
                                  double base_roughness) {
  if (base_roughness < 1)
    return BlendedDarkening(eta, alpha, base_roughness).Albedo(base_color);
  const double k = InternalReflection(eta);
  const double e = usd_scene_import::OpenPbrCoatAlbedo(eta, alpha);
  return (1 - e) * (1 - k) * base_color / (1 - k * base_color);
}

double CoatedBaseColorFor(double reflectance, double eta, double alpha, double base_roughness) {
  const double target = CoatingDiffuseAlbedo(reflectance, eta, alpha);
  if (base_roughness < 1) {
    // The albedo rises with b; solved by bisection.
    const BlendedDarkening model(eta, alpha, base_roughness);
    if (target >= model.Albedo(1)) return 1;
    double lo = 0, hi = 1;
    for (int i = 0; i < 60; ++i) {
      const double mid = 0.5 * (lo + hi);
      (model.Albedo(mid) < target ? lo : hi) = mid;
    }
    return std::clamp(0.5 * (lo + hi), 0.0, 1.0);
  }
  const double k = InternalReflection(eta);
  const double e = usd_scene_import::OpenPbrCoatAlbedo(eta, alpha);
  // (1 - E) (1 - K) b / (1 - K b) = target  =>  b = target / ((1 - E)(1 - K) + K target)
  const double b = target / ((1 - e) * (1 - k) + k * target);
  return std::clamp(b, 0.0, 1.0);
}

double CoatedBaseColorFactor(double eta, double alpha, double base_roughness) {
  return CoatedBaseColorFor(0.5, eta, alpha, base_roughness) / 0.5;
}

double CoatDarkeningBaseRoughness(double specular_weight, double specular_ior, double coat_ior,
                                  double specular_roughness) {
  // OpenPBR's graph: eta_s = specular_ior / coat_ior (or its inverse below 1),
  // F_s = clamp(specular_weight F0(eta_s)), r_d = lerp(1, r, F_s).
  if (specular_ior <= 0 || coat_ior <= 0) return 1;
  double eta_s = specular_ior / coat_ior;
  if (eta_s <= 1) eta_s = coat_ior / specular_ior;
  const double f0 = std::pow((eta_s - 1) / (eta_s + 1), 2);
  const double fs = std::clamp(specular_weight * f0, 0.0, 0.99999);
  const double r = std::clamp(specular_roughness, 0.0, 1.0);
  return 1 + (r - 1) * fs;
}

double ClearcoatBaseFactor(double coat_weight, double eta, double alpha) {
  const double t = 1 - std::clamp(coat_weight, 0.0, 1.0) * usd_scene_import::OpenPbrCoatAlbedo(eta, alpha);
  return 1 / t;
}

double SpecularBaseFactor(double specular_weight, double eta, double alpha, double metallic) {
  if (!(eta > 0)) return 1;
  if (eta < 1) eta = 1 / eta;
  if (eta == 1) return 1;
  const double w = std::clamp(specular_weight, 0.0, 1.0);
  const double e =
      w * std::clamp(usd_scene_import::OpenPbrCoatAlbedo(eta, std::clamp(alpha, 0.0, 1.0)), 0.0, 0.999);
  const double m = std::clamp(metallic, 0.0, 1.0);
  // The diffuse part lacks (1 - m) e base_color; raising base_color by k - 1
  // adds ((1 - m)(1 - e) + m)(k - 1) base_color (diffuse under the layer, metal).
  return 1 + (1 - m) * e / ((1 - m) * (1 - e) + m);
}

CoatedSpecular SpecularUnderCoat(double eta, double coat_ior, double coat_weight) {
  CoatedSpecular out;
  const double w = std::clamp(coat_weight, 0.0, 1.0);
  const double c = coat_ior;
  if (eta < 1) eta = 1 / eta;  // the same reflectance
  if (w <= 0 || c <= 0) {
    out.ior = eta;
    return out;
  }
  const auto f0 = [](double n) { return std::pow((n - 1) / (n + 1), 2); };
  // Above coat_ior: eta_s = s (1 - w + w / c), increasing.
  const double at_coat = (1 - w) * c + w;
  if (eta >= at_coat) {
    out.ior = eta / (1 - w + w / c);
    return out;
  }
  if (w >= 1) {  // eta_s = c / s below the coat's index
    out.ior = c / std::max(eta, 1.0);
    return out;
  }
  // Below coat_ior: eta_s = (1 - w) s + w c / s, lowest at s* = sqrt(w c / (1 - w)).
  const double lowest = 2 * std::sqrt((1 - w) * w * c);
  if (eta >= lowest) {
    const double disc = std::max(eta * eta - 4 * (1 - w) * w * c, 0.0);
    out.ior = (eta + std::sqrt(disc)) / (2 * (1 - w));  // the root on the branch through c
    return out;
  }
  out.ior = std::sqrt(w * c / (1 - w));
  const double floor_f0 = f0(lowest);
  out.weight = floor_f0 > 0 ? std::clamp(f0(eta) / floor_f0, 0.0, 1.0) : 0.0;
  return out;
}

}  // namespace usd_mitsuba
