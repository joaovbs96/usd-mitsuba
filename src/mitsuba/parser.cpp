// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/parser.h"

#include <cstddef>
#include <string>

#include "mitsuba/interpret.h"

namespace usd_mitsuba {

bool ParseMitsubaScene(std::string_view bytes, const ParseOptions& options, SceneDescription* scene,
                       usd_scene_import::Problems* problems) {
  SceneTree tree;
  const size_t first = problems->size();
  if (!ParseMitsubaTree(bytes, options, &tree, problems)) return false;
  *scene = SceneDescription();
  const bool ok = InterpretScene(tree, options, scene, problems);
  for (size_t i = first; i < problems->size(); ++i) {
    const usd_scene_import::Problem& p = (*problems)[i];
    if (p.severity == usd_scene_import::Severity::kWarning)
      scene->dropped.push_back(usd_scene_import::FormatProblem(p));
    else if (p.severity == usd_scene_import::Severity::kNote)
      scene->notes.push_back(usd_scene_import::FormatProblem(p));
  }
  return ok;
}

bool SniffMitsubaScene(std::string_view head) {
  // Skip the XML declaration, comments and a DOCTYPE; the first real element
  // decides.
  size_t pos = 0;
  while (true) {
    pos = head.find('<', pos);
    if (pos == std::string_view::npos || pos + 1 >= head.size()) return false;
    const char next = head[pos + 1];
    if (next == '?' || next == '!') {
      if (head.substr(pos, 4) == "<!--") {
        const size_t end = head.find("-->", pos + 4);
        if (end == std::string_view::npos) return false;
        pos = end + 3;
      } else {
        const size_t end = head.find('>', pos);
        if (end == std::string_view::npos) return false;
        pos = end + 1;
      }
      continue;
    }
    break;
  }
  if (head.substr(pos, 6) != "<scene") return false;
  const size_t end = head.find('>', pos);
  if (end == std::string_view::npos) return false;
  const std::string_view tag = head.substr(pos, end - pos);
  return tag.find("version") != std::string_view::npos;
}

}  // namespace usd_mitsuba
