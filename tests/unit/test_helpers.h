// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Helpers for the parser and shape tests: scenes parsed from text, with files
// served from memory.

#ifndef USD_MITSUBA_TESTS_TEST_HELPERS_H
#define USD_MITSUBA_TESTS_TEST_HELPERS_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "mitsuba/parser.h"
#include "mitsuba/tree.h"
#include "test_support.h"

namespace helpers {

using usd_mitsuba::FileReader;
using usd_mitsuba::ParseOptions;
using usd_mitsuba::SceneDescription;
using usd_mitsuba::SceneTree;
using usd_scene_import::Mat4;
using usd_scene_import::Problems;
using usd_scene_import::Vec3;

// Files by forward-slash path, as the reader sees them.
struct MemoryFiles {
  std::map<std::string, std::string> files;
  int reads = 0;

  ParseOptions Options(const std::string& source = "d/scene.xml") {
    ParseOptions options;
    options.source_path = source;
    options.reader = [this](const std::string& path, size_t, std::string* bytes,
                            std::string* error) {
      std::string key = path;
      std::replace(key.begin(), key.end(), '\\', '/');
      auto it = files.find(key);
      if (it == files.end()) {
        *error = "cannot open '" + key + "'";
        return false;
      }
      ++reads;
      *bytes = it->second;
      return true;
    };
    return options;
  }
};

inline bool MessageContains(const Problems& problems, const std::string& text) {
  for (const auto& p : problems)
    if (p.message.find(text) != std::string::npos) return true;
  return false;
}

inline int CountWarnings(const Problems& problems) {
  int n = 0;
  for (const auto& p : problems)
    if (p.severity == usd_scene_import::Severity::kWarning) ++n;
  return n;
}

// A folder for scenes and images written by a test, emptied first.
inline std::filesystem::path FreshFolder(const std::string& name) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);
  return dir;
}

// The header of an OpenEXR file (one half R, G, B pixel, `compression` as
// OpenEXR codes it) that carries `chromaticities` (red, green, blue and white
// x, y): enough for the importer, which reads only the header. Returns the
// size of the file.
inline std::uintmax_t WriteExrHeader(const std::filesystem::path& file, const float chromaticities[8],
                                     unsigned char compression = 0) {
  std::string bytes("\x76\x2f\x31\x01\x02\x00\x00\x00", 8);
  auto attribute = [&](const char* name, const char* type, const std::string& value) {
    bytes.append(name, std::strlen(name) + 1);
    bytes.append(type, std::strlen(type) + 1);
    const int size = static_cast<int>(value.size());
    bytes.append(reinterpret_cast<const char*>(&size), 4);
    bytes += value;
  };
  std::string channels;
  for (const char* name : {"B", "G", "R"}) {
    channels.append(name, 2);
    const int fields[4] = {1 /* half */, 0, 1, 1};
    channels.append(reinterpret_cast<const char*>(fields), 16);
  }
  channels += '\0';
  const int window[4] = {0, 0, 0, 0};
  const float one = 1.0f, center[2] = {0.0f, 0.0f};
  attribute("channels", "chlist", channels);
  attribute("chromaticities", "chromaticities", std::string(reinterpret_cast<const char*>(chromaticities), 32));
  attribute("compression", "compression", std::string(1, static_cast<char>(compression)));
  attribute("dataWindow", "box2i", std::string(reinterpret_cast<const char*>(window), 16));
  attribute("displayWindow", "box2i", std::string(reinterpret_cast<const char*>(window), 16));
  attribute("lineOrder", "lineOrder", std::string(1, '\0'));
  attribute("pixelAspectRatio", "float", std::string(reinterpret_cast<const char*>(&one), 4));
  attribute("screenWindowCenter", "v2f", std::string(reinterpret_cast<const char*>(center), 8));
  attribute("screenWindowWidth", "float", std::string(reinterpret_cast<const char*>(&one), 4));
  bytes += '\0';
  std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  return bytes.size();
}

inline Vec3 Apply(const Mat4& m, const Vec3& p) { return usd_scene_import::TransformPoint(m, p); }

inline bool Near(const Vec3& a, const Vec3& b, double eps = 1e-6) {
  return std::fabs(a[0] - b[0]) <= eps && std::fabs(a[1] - b[1]) <= eps &&
         std::fabs(a[2] - b[2]) <= eps;
}

}  // namespace helpers

#define CHECK_VEC(a, b)                                                                   \
  do {                                                                                    \
    if (!helpers::Near((a), (b)))                                                         \
      test_support::Fail(__FILE__, __LINE__, "CHECK_VEC(" #a ", " #b ")");                \
  } while (0)

#endif  // USD_MITSUBA_TESTS_TEST_HELPERS_H
