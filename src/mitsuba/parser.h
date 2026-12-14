// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Mitsuba scene files (XML) to a SceneDescription. No OpenUSD here.

#ifndef USD_MITSUBA_PARSER_H
#define USD_MITSUBA_PARSER_H

#include <string_view>

#include "mitsuba/scene.h"
#include "mitsuba/tree.h"
#include "usd_scene_import/io/problems.h"

namespace usd_mitsuba {

// Parses a Mitsuba scene held in `bytes` (see tree.h and interpret.h). The
// file must be well-formed XML whose root element is <scene> with a `version`
// attribute of the form N, N.N or N.N.N. Returns false with an error in
// `problems` otherwise; the messages carry line numbers and never quote the
// file's content, so a different .xml file gives a clear "not a Mitsuba
// scene" error. The warnings about dropped elements are also copied to
// `scene->dropped`; the notes (Severity::kNote) go to `scene->notes`.
bool ParseMitsubaScene(std::string_view bytes, const ParseOptions& options, SceneDescription* scene,
                       usd_scene_import::Problems* problems);

// A cheap check on the first bytes of a file: true when the first element is
// <scene> and has a version attribute.
bool SniffMitsubaScene(std::string_view head);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_PARSER_H
