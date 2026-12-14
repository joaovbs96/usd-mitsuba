// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The colour space of an OpenEXR image, from the `chromaticities` attribute
// of its header. No OpenUSD here.

#ifndef USD_MITSUBA_EXR_SPACE_H
#define USD_MITSUBA_EXR_SPACE_H

#include <string>

#include "mitsuba/tree.h"

namespace usd_mitsuba {

struct ExrSpace {
  enum class Kind {
    kRec709,   // no chromaticities attribute, or Rec. 709 / sRGB primaries: nothing to convert
    kTagged,   // a colour space MaterialX names: `tag`
    kXyz,      // XYZ stored as RGB
    kUnknown,  // other chromaticities: no colour space to tag
  };
  Kind kind = Kind::kRec709;
  std::string tag;  // kTagged: lin_rec2020, lin_p3d65 or lin_ap0
};

// Classifies the chromaticities (red, green, blue and white x, y) the way
// Mitsuba 3 compares them: squared distance below 1e-6.
ExrSpace ClassifyChromaticities(const float chromaticities[8]);

// Reads the header of the EXR file `name` that `el` refers to (searched like
// other relative files) and classifies it. A file that is not an EXR, cannot
// be read or has no chromaticities is kRec709. Only the header is read.
ExrSpace ExrSpaceOf(const Element& el, const SceneTree& tree, const std::string& name);

// The same for a path that is already resolved.
ExrSpace ExrSpaceOfFile(const std::string& path);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_EXR_SPACE_H
