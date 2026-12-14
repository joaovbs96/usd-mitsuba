// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The element tree of a Mitsuba scene: the XML after <default>/$name
// substitution, <include> expansion and the version upgrade, with typed
// property values. No OpenUSD here.

#ifndef USD_MITSUBA_TREE_H
#define USD_MITSUBA_TREE_H

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/problems.h"

namespace usd_mitsuba {

// Reads a file by path: returns false and sets `error` (which names the path,
// never file content) when it cannot be read or is larger than `max_bytes`.
using FileReader = std::function<bool(const std::string& path, size_t max_bytes,
                                      std::string* bytes, std::string* error)>;

struct ParseOptions {
  // Reads included files and mesh files. Null: nothing can be read from
  // disk (an <include> is an error and mesh shapes are dropped).
  FileReader reader;
  // The resolved path of the root file; relative <include> and mesh paths are
  // resolved against its folder. Empty for text without a location.
  std::string source_path;
  int max_include_depth = 16;
  // Total number of <include> elements expanded; stops include bombs.
  int max_includes = 256;
};

struct Value {
  enum class Kind {
    kFloat, kInteger, kBoolean, kString, kRgb, kSpectrum, kBlackbody, kPoint, kVector,
    kTransform, kRef
  };
  Kind kind = Kind::kString;
  double number = 0;   // kFloat, kInteger, kBlackbody (temperature)
  bool boolean = false;
  std::string text;    // kString; kRef id; kSpectrum as written (value or filename)
  bool srgb = false;   // kRgb written with the <srgb> tag: gamma-encoded
  usd_scene_import::Vec3 vec{0, 0, 0};  // kRgb, kPoint, kVector; kBlackbody: x is `scale` (1)
  usd_scene_import::Mat4 matrix = usd_scene_import::Mat4Identity();  // kTransform
  int line = 0;
};

// A plugin element (<shape>, <bsdf>, ...) or the <scene> root.
struct Element {
  std::string tag;   // "scene", "shape", "sensor", ...
  std::string type;  // the `type` attribute
  std::string id;
  std::string name;  // the `name` attribute when the element is a named property
  int line = 0;
  int file = 0;      // index into SceneTree::file_dirs
  std::map<std::string, Value> props;  // typed properties by name
  std::vector<Element> children;       // nested plugins, document order
  std::vector<std::string> refs;       // ids of unnamed <ref> children
  // For each unnamed <ref>, the number of `children` that came before it, so
  // the document order of nested plugins and refs can be rebuilt.
  std::vector<size_t> ref_position;
};

struct SceneTree {
  std::string version;  // of the root file
  Element root;
  // Per file (0 is the root): the folders relative paths are searched in, the
  // file's own folder first, then those of the files that included it.
  std::vector<std::vector<std::string>> file_dirs;
};

// Parses a scene file's bytes into a tree. False with an error in `problems`
// for malformed XML, a wrong root, a malformed value, an unreadable or
// cyclic <include>. Unsupported elements are dropped with a warning.
bool ParseMitsubaTree(std::string_view bytes, const ParseOptions& options, SceneTree* tree,
                      usd_scene_import::Problems* problems);

// Mitsuba 3's camelCase to snake_case rule for property names ("intIOR" to
// "int_ior"): an underscore before each lower-to-upper step, and the run of
// capitals that follows is lowered.
std::string MitsubaSnakeCase(std::string_view name);

// Finds the property, or null.
const Value* FindProp(const Element& element, const std::string& name);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_TREE_H
