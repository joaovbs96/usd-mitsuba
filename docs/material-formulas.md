# Material formulas

For contributors: the equations behind [materials.md](materials.md). Code:
`materials.cpp`, `plastic.cpp`, `coating.cpp` and `emitters.cpp` in
`src/mitsuba`, and in `external/core` `src/io/microfacet.cpp`, `conductor.cpp`,
`medium.cpp`, `radiometry.cpp`.

Sources: [Mitsuba 3.9.1](https://github.com/mitsuba-renderer/mitsuba3/tree/v3.9.1),
[Mitsuba 0.6 at 10af06f](https://github.com/mitsuba-renderer/mitsuba/tree/10af06f365886c1b6dd8818e0a3841078a62f283)
(`roughdiffuse`, `coating`, `roughcoating`, `phong`, `ward`),
[OpenPBR Surface 1.1.2](https://academysoftwarefoundation.github.io/OpenPBR/),
[MaterialX 1.39.5's OpenPBR](https://github.com/AcademySoftwareFoundation/MaterialX/blob/v1.39.5/libraries/bxdf/open_pbr_surface.mtlx).

## Roughness

For alphas `hi` and `lo`, the exact inverse of OpenPBR's mapping:

```
specular_roughness            = ((hi^2 + lo^2) / 2)^(1/4)
specular_roughness_anisotropy = 1 - lo / hi
```

If `alpha_v` is larger, `geometry_tangent` reads MaterialX's `bitangent` node.
Beckmann uses `alpha_ggx = alpha / 1.1`, the best fit of the cosine-weighted
lobes over 0 to 75 degrees and alphas 0.05 to 0.7.

## Conductors

```
base_color     = F0 = ((n - 1)^2 + k^2) / ((n + 1)^2 + k^2)
specular_color = F_exact(1/7; n, k) / (F0 + (1 - F0) (1 - 1/7)^5)
```

F82 is then exact at normal incidence and at cosine 1/7. If `specular_color`
exceeds 1, it is 1 and F0 keeps the hemispherical albedo
`F0 + (1 - F0) / 21`. A constant `specular_reflectance` s becomes
`specular_weight = mean(s)` and two colours so that the product is `s F` at
both angles. The metal table is RGB data from the Tungsten renderer (NOTICE of
`external/core`); AlSb's red F0 is clamped.

## Albedo matches

All matches compare the cosine-weighted hemispherical albedo; `E` is the albedo
of OpenPBR's specular layer or coat.

| Bsdf | `base_color` |
| --- | --- |
| `plastic`, `roughplastic` | `d / (1 - m Fdr_int) T^2 / eta^2 / (1 - E)`, m = d if `nonlinear`, else 1 |
| `phong`, `ward` | `d / (1 - E)` |
| `principled` | `base_color / (1 - E)`, less for a metal; under a clearcoat also `/ (1 - coat_weight E_coat)` |
| `coating`, `roughcoating` | Solution of `(1 - E)(1 - K) b / (1 - K b) = R (1 - Fdr)^2 / eta^2` |

`d`, `R`: diffuse reflectance and nested diffuse albedo. `T`, `Fdr_int`: mean
transmittance from outside and reflectance from inside, for Mitsuba's
distribution. `Fdr`: mean outside reflectance. `K`: OpenPBR's coat darkening,
`1 - (1 - F0) / eta^2`, blended by the base roughness. Textures use the same
equation per texel (under a coating, the factor for albedo 0.5).

## Coatings

`coat_color = exp(-2 sigma_a thickness)`. A nested `specular_ior` is multiplied
by `coat_ior`, because OpenPBR divides it by the coat's index and Mitsuba 0.6
does not.

## principled

```
specular         eta = 2 / (1 - sqrt(0.08 specular)) - 1
spec_tint        specular_color = mix(1, base_color / lum(base_color), spec_tint)
sheen_tint       fuzz_color     = mix(1, base_color / lum(base_color), sheen_tint)
anisotropic      alpha_u, alpha_v = alpha / aspect, alpha aspect, with aspect = sqrt(1 - 0.9 anisotropic)
clearcoat        coat_weight = 0.25 clearcoat, coat_ior 1.5, coat_darkening 0
clearcoat_gloss  coat_roughness = sqrt(lerp(0.1, 0.001, gloss))
spec_trans       transmission_color = sqrt(base_color); principledthin: base_color
diff_trans       subsurface_weight 1, subsurface_color = base_color, anisotropy = diff_trans - 1
```

Under a clearcoat, `specular_ior` is set so that its value relative to the coat
is Mitsuba's index.

## phong and ward

```
phong          alpha_ggx = sqrt(2 / (exponent + 2)) / 1.8
ward           alpha_ggx = alpha / 1.1
specular_ior   (1 + sqrt(F0)) / (1 - sqrt(F0)), with F0 = min(mean(specular_reflectance), 0.95)
specular_color specular_reflectance / mean(specular_reflectance), at most 1
```

## Interior media

```
transmission_depth   = 1 / max(sigma_t)
transmission_color   = exp(-sigma_t transmission_depth)
transmission_scatter = albedo sigma_t transmission_depth
```

## Textures

Mitsuba's v = 0 is the top image row, MaterialX's the bottom; with
`F(u, v) = (u, 1 - v)` the lookup is `F to_uv F`. The bitangent derived from
`st` therefore points the other way than Mitsuba's; where frames disagree the
`normalmap` node has scale (1, -1). Bump maps do not need it.

MaterialX's `bump` has a factor of 1/16 and unit tangents, Mitsuba divides by
`|dp/du|` and `|dp/dv|`: the plugin authors `16 scale / length`.

For `measured`, the distribution is normalised so that the integral of
`D cos(theta)` is 1, and `D(0) = 1 / (pi alpha^2)` fixes the GGX alpha. The
albedo per elevation is the mean of the `spectra` grid. Dielectric lobes use
`base_color = (albedo - 0.04) / 0.96`.

## Emission

`emission_luminance` is the Rec. 709 luminance of the radiance and
`emission_color` the radiance divided by it. A textured radiance goes to
`emission_color` with luminance 1.
