// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/plastic.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>

#include "usd_scene_import/io/microfacet.h"

namespace usd_mitsuba {

namespace {

using usd_scene_import::kPi;
using usd_scene_import::Vec3;

double Dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vec3 Normalize(const Vec3& v) {
  const double l = std::sqrt(Dot(v, v));
  return {v[0] / l, v[1] / l, v[2] / l};
}

// Smith's shadowing of one direction `v` (z up) on the microfacet `m`, as
// Mitsuba evaluates it: zero when v and m are on different sides; Beckmann
// with the rational approximation.
double SmithG1(const Vec3& v, const Vec3& m, double alpha, bool beckmann) {
  if (Dot(v, m) * v[2] <= 0) return 0;
  const double cos2 = v[2] * v[2];
  const double tan2 = std::max(0.0, 1 - cos2) / cos2;
  if (tan2 <= 0) return 1;
  if (beckmann) {
    const double a = 1 / (alpha * std::sqrt(tan2));
    if (a >= 1.6) return 1;
    return (3.535 * a + 2.181 * a * a) / (1 + 2.276 * a + 2.577 * a * a);
  }
  return 2 / (1 + std::sqrt(1 + alpha * alpha * tan2));
}

// The reflected and transmitted energy of one microfacet `m` hit from `wi`.
MicrofacetEnergy Scatter(const Vec3& wi, const Vec3& m, double eta, double alpha, bool beckmann) {
  MicrofacetEnergy e;
  const double c = Dot(wi, m);
  if (c <= 0) return e;
  const double f = usd_scene_import::DielectricFresnel(c, eta);
  const Vec3 wr{2 * c * m[0] - wi[0], 2 * c * m[1] - wi[1], 2 * c * m[2] - wi[2]};
  e.reflected = f * SmithG1(wr, m, alpha, beckmann);
  const double cos_t2 = 1 - (1 - c * c) / (eta * eta);
  if (f < 1 && cos_t2 > 0) {
    const double k = c / eta - std::sqrt(cos_t2);
    const Vec3 wt{-wi[0] / eta + k * m[0], -wi[1] / eta + k * m[1], -wi[2] / eta + k * m[2]};
    e.transmitted = (1 - f) * SmithG1(wt, m, alpha, beckmann);
  }
  return e;
}

// The cosine-weighted average of f over the incident hemisphere (midpoint
// rule; 64 cells keep the kink of a nearly smooth interface at its critical
// angle within 3e-4).
template <typename F>
double CosineAverage(F f) {
  const int n = 64;
  double sum = 0;
  for (int i = 0; i < n; ++i) {
    const double mu = (i + 0.5) / n;
    sum += f(mu) * 2 * mu;
  }
  return sum / n;
}

PlasticInterfaceTerms SmoothTerms(double eta) {
  PlasticInterfaceTerms t;
  t.fdr_int = FresnelDiffuseReflectance(1.0 / eta);
  const int n = 512;
  double reflected = 0;
  for (int i = 0; i < n; ++i) {
    const double mu = (i + 0.5) / n;
    reflected += usd_scene_import::DielectricFresnel(mu, eta) * 2 * mu;
  }
  t.transmittance = 1 - reflected / n;
  return t;
}

double MatchScale(const PlasticInterfaceTerms& t, double eta, double openpbr_alpha) {
  return t.transmittance * t.transmittance / (eta * eta) /
         (1 - usd_scene_import::OpenPbrDielectricAlbedo(eta, openpbr_alpha));
}

}  // namespace

double FresnelDiffuseReflectance(double eta) {
  const double inv = 1 / eta;
  if (eta < 1) return 0.0636 * inv + eta * (eta * -1.4399 + 0.7099) + 0.6681;
  return 0.919317 +
         inv * (-3.4793 + inv * (6.75335 + inv * (-7.80989 + inv * (4.98554 + inv * -1.36881))));
}

MicrofacetEnergy RoughDielectricEnergy(double cos_i, double eta, double alpha, bool beckmann) {
  MicrofacetEnergy sum;
  cos_i = std::clamp(cos_i, 1e-6, 1.0);
  const Vec3 wi{std::sqrt(1 - cos_i * cos_i), 0, cos_i};
  // Integrated over the visible microfacet normals (D(m) G1(wi) <wi, m> / cos_i,
  // which integrates to 1) on a midpoint grid in the two sample dimensions; the
  // integrand is symmetric in phi, so half the circle is enough.
  const int n = 48;
  if (beckmann) {
    // Beckmann's tail is light: sample D(m) cos(m) and weight by the
    // visible-normal ratio G1(wi) <wi, m> / (cos_i cos(m)).
    const double g1 = SmithG1(wi, {0, 0, 1}, alpha, true);
    for (int i = 0; i < n; ++i) {
      const double tan2 = -alpha * alpha * std::log(1 - (i + 0.5) / n);
      const double cos_m = 1 / std::sqrt(1 + tan2), sin_m = std::sqrt(1 - cos_m * cos_m);
      for (int j = 0; j < n; ++j) {
        const double phi = kPi * (j + 0.5) / n;
        const Vec3 m{sin_m * std::cos(phi), sin_m * std::sin(phi), cos_m};
        const double w = g1 * Dot(wi, m) / (cos_i * cos_m);
        if (w <= 0) continue;
        const MicrofacetEnergy e = Scatter(wi, m, eta, alpha, true);
        sum.reflected += w * e.reflected;
        sum.transmitted += w * e.transmitted;
      }
    }
  } else {
    // GGX: sample the visible normals directly (Heitz 2018), weight 1.
    const Vec3 vh = Normalize({alpha * wi[0], alpha * wi[1], wi[2]});
    const double len = std::sqrt(vh[0] * vh[0] + vh[1] * vh[1]);
    const Vec3 t1 = len > 0 ? Vec3{-vh[1] / len, vh[0] / len, 0} : Vec3{1, 0, 0};
    const Vec3 t2{vh[1] * t1[2] - vh[2] * t1[1], vh[2] * t1[0] - vh[0] * t1[2],
                  vh[0] * t1[1] - vh[1] * t1[0]};
    const double s = 0.5 * (1 + vh[2]);
    for (int i = 0; i < n; ++i) {
      const double r = std::sqrt((i + 0.5) / n);
      for (int j = 0; j < n; ++j) {
        // half the disk: wi lies in the xz plane, so the integrand is even in p1 (along y)
        const double phi = kPi * ((j + 0.5) / n - 0.5);
        const double p1 = r * std::cos(phi);
        const double p2 = (1 - s) * std::sqrt(std::max(0.0, 1 - p1 * p1)) + s * r * std::sin(phi);
        const double p3 = std::sqrt(std::max(0.0, 1 - p1 * p1 - p2 * p2));
        const Vec3 nh{p1 * t1[0] + p2 * t2[0] + p3 * vh[0], p1 * t1[1] + p2 * t2[1] + p3 * vh[1],
                      p1 * t1[2] + p2 * t2[2] + p3 * vh[2]};
        const Vec3 m = Normalize({alpha * nh[0], alpha * nh[1], std::max(1e-9, nh[2])});
        const MicrofacetEnergy e = Scatter(wi, m, eta, alpha, false);
        sum.reflected += e.reflected;
        sum.transmitted += e.transmitted;
      }
    }
  }
  sum.reflected /= n * n;
  sum.transmitted /= n * n;
  return sum;
}

PlasticInterfaceTerms PlasticTermsFor(const PlasticInterface& interface) {
  if (!(interface.alpha > 0)) return SmoothTerms(interface.eta);
  // Scenes reuse a few interfaces many times; the integrals are costly, so they are cached.
  static std::mutex mutex;
  static std::map<std::tuple<double, double, bool>, PlasticInterfaceTerms> cache;
  const double eta = interface.eta, alpha = interface.alpha;
  const bool beckmann = interface.beckmann;
  const auto key = std::make_tuple(eta, alpha, beckmann);
  {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
  }
  PlasticInterfaceTerms t;
  t.transmittance = CosineAverage(
      [&](double mu) { return RoughDielectricEnergy(mu, eta, alpha, beckmann).transmitted; });
  t.fdr_int = CosineAverage(
      [&](double mu) { return RoughDielectricEnergy(mu, 1 / eta, alpha, beckmann).reflected; });
  std::lock_guard<std::mutex> lock(mutex);
  cache.emplace(key, t);
  return t;
}

PlasticBaseColor PlasticBaseColorFor(const usd_scene_import::Vec3& rgb,
                                     const PlasticInterface& mitsuba, double openpbr_alpha,
                                     bool nonlinear) {
  const PlasticInterfaceTerms t = PlasticTermsFor(mitsuba);
  const double scale = MatchScale(t, mitsuba.eta, openpbr_alpha);
  PlasticBaseColor out;
  for (int i = 0; i < 3; ++i) {
    const double r = rgb[i];
    const double b = r / (1 - (nonlinear ? r : 1) * t.fdr_int) * scale;
    if (b > 1 || b < 0) ++out.clamped;
    out.color[i] = std::clamp(b, 0.0, 1.0);
  }
  return out;
}

double PlasticLinearFactor(const PlasticInterface& mitsuba, double openpbr_alpha) {
  const PlasticInterfaceTerms t = PlasticTermsFor(mitsuba);
  return MatchScale(t, mitsuba.eta, openpbr_alpha) / (1 - t.fdr_int);
}

PlasticNonlinearTerms PlasticNonlinearTermsFor(const PlasticInterface& mitsuba,
                                               double openpbr_alpha) {
  const PlasticInterfaceTerms t = PlasticTermsFor(mitsuba);
  const double scale = MatchScale(t, mitsuba.eta, openpbr_alpha);
  return {1 / scale, t.fdr_int / scale};
}

}  // namespace usd_mitsuba
