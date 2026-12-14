// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The element tree of a scene to a SceneDescription: shapes (meshes read
// through the core's readers), shape groups and instances, sensors, and the
// list of what is not imported. No OpenUSD here.

#ifndef USD_MITSUBA_INTERPRET_H
#define USD_MITSUBA_INTERPRET_H

#include "mitsuba/scene.h"
#include "mitsuba/tree.h"
#include "usd_scene_import/io/problems.h"

namespace usd_mitsuba {

// Reads shapes and sensors out of `tree`. Elements that are not supported are
// dropped with a warning in `problems`; an error (duplicate ids) returns
// false. Mesh files are read with `options.reader`, relative to the file that
// names them.
bool InterpretScene(const SceneTree& tree, const ParseOptions& options, SceneDescription* scene,
                    usd_scene_import::Problems* problems);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_INTERPRET_H
