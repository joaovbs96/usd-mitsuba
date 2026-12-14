// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// SceneDescription to USD prims.

#ifndef USD_MITSUBA_AUTHOR_H
#define USD_MITSUBA_AUTHOR_H

#include <pxr/pxr.h>
#include <pxr/usd/usd/stage.h>

#include "mitsuba/scene.h"

namespace usd_mitsuba {

// Mitsuba scenes define no up axis or unit. The defaults treat the source as
// Y up with one unit per metre, which is the stage's own convention, so no
// conversion transform is needed. A scene authored in another convention is
// converted on one transform of the default prim, or, with `convert` off,
// the stage declares the source's up axis and unit instead.
struct AuthorOptions {
  char source_up_axis = 'Y';  // 'Y' or 'Z'
  double source_meters_per_unit = 1;
  bool convert = true;
};

// Authors the scene into an empty in-memory stage:
//   /Scene                       default prim (Xform), carries the conversion
//   /Scene/Materials/Default     the grey open_pbr_surface material
//   /Scene/Materials/<bsdf>      one open_pbr_surface material per bsdf
//   /Scene/Materials/<shape>_Emission   one emissive material per area emitter
//   /Scene/Shapes/<id or type_n> shapes (meshes, gprims, basis curves) with their local transforms
//   /Scene/Prototypes/<group>    shapegroups (class prims) used by instances
//   /Scene/Cameras/<id or type_n>
//   /Scene/Lights/<id or type_n>  point, spot, distant and dome lights
//   /Scene/Render/{Settings,Products/<camera>,Vars/color}   film size, one product per sensor
// The layer metadata `customLayerData["mitsuba"]` has the source version and
// the list of dropped elements and the informational notes.
void AuthorScene(const SceneDescription& scene, const AuthorOptions& options,
                 const PXR_NS::UsdStageRefPtr& stage);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_AUTHOR_H
