// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/fileFormat.h"

#include <cmath>
#include <memory>
#include <ostream>
#include <string_view>

#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/base/tf/registryManager.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/type.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/usd/stage.h>

#include "mitsuba/author.h"
#include "mitsuba/parser.h"
#include "mitsuba/scene.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/number.h"
#include "usd_scene_import/io/problems.h"
#include "usd_scene_import/usd/format_support.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(UsdMitsubaFileFormatTokens, USD_MITSUBA_FILE_FORMAT_TOKENS);

TF_REGISTRY_FUNCTION(TfType) { SDF_DEFINE_FILE_FORMAT(UsdMitsubaFileFormat, SdfFileFormat); }

UsdMitsubaFileFormat::UsdMitsubaFileFormat()
    : SdfFileFormat(UsdMitsubaFileFormatTokens->Id, UsdMitsubaFileFormatTokens->Version,
                    UsdMitsubaFileFormatTokens->Target,
                    UsdMitsubaFileFormatTokens->Extension.GetString()) {}

UsdMitsubaFileFormat::~UsdMitsubaFileFormat() = default;

bool UsdMitsubaFileFormat::CanRead(const std::string& file) const {
  if (TfStringToLower(TfGetExtension(file)) != UsdMitsubaFileFormatTokens->Extension.GetString())
    return false;
  std::shared_ptr<ArAsset> asset = ArGetResolver().OpenAsset(ArResolvedPath(file));
  if (!asset) return false;
  const size_t size = asset->GetSize() < 4096 ? asset->GetSize() : 4096;
  std::unique_ptr<char[]> head(new char[size + 1]);
  if (asset->Read(head.get(), size, 0) != size) return false;
  return usd_mitsuba::SniffMitsubaScene(std::string_view(head.get(), size));
}

bool UsdMitsubaFileFormat::Read(SdfLayer* layer, const std::string& resolvedPath,
                                bool /*metadataOnly*/) const {
  std::string bytes, error;
  if (!usd_scene_import::OpenAssetBytes(resolvedPath, usd_scene_import::kMaxSourceBytes, &bytes,
                                        &error)) {
    TF_RUNTIME_ERROR("%s", error.c_str());
    return false;
  }
  return ReadText(layer, bytes, resolvedPath, resolvedPath);
}

bool UsdMitsubaFileFormat::ReadFromString(SdfLayer* layer, const std::string& str) const {
  return ReadText(layer, str, "<string>", std::string());
}

namespace {

// The authoring options from the layer's file format arguments. The values
// are untrusted: unknown or malformed ones are ignored with a warning, and
// none of them names a file.
usd_mitsuba::AuthorOptions OptionsFromArguments(const SdfLayer& layer) {
  usd_mitsuba::AuthorOptions options;
  const SdfFileFormat::FileFormatArguments& args = layer.GetFileFormatArguments();
  auto find = [&](const char* name) -> const std::string* {
    auto it = args.find(name);
    return it == args.end() ? nullptr : &it->second;
  };
  if (const std::string* v = find("mitsubaSourceUpAxis")) {
    const std::string lower = TfStringToLower(*v);
    if (lower == "y") options.source_up_axis = 'Y';
    else if (lower == "z") options.source_up_axis = 'Z';
    else TF_WARN("mitsubaSourceUpAxis must be Y or Z; Y is used");
  }
  if (const std::string* v = find("mitsubaSourceMetersPerUnit")) {
    double n = 0;
    size_t used = 0;
    if (usd_scene_import::ParseCNumber(*v, &n, &used) && used == v->size() && n > 0 &&
        std::isfinite(n))
      options.source_meters_per_unit = n;
    else
      TF_WARN("mitsubaSourceMetersPerUnit must be a positive number; 1 is used");
  }
  if (const std::string* v = find("mitsubaConvertAxes")) {
    const std::string lower = TfStringToLower(*v);
    if (lower == "0" || lower == "false") options.convert = false;
    else if (lower != "1" && lower != "true")
      TF_WARN("mitsubaConvertAxes must be 0 or 1; 1 is used");
  }
  return options;
}

}  // namespace

bool UsdMitsubaFileFormat::ReadText(SdfLayer* layer, const std::string& text,
                                    const std::string& source,
                                    const std::string& base_path) const {
  // invalidValues is checked first: an unknown value is an error and the
  // layer does not open.
  usd_scene_import::ErrorPolicy policy = usd_scene_import::ErrorPolicy::kDrop;
  std::string argument_error;
  if (!usd_scene_import::ErrorPolicyFromArguments(layer->GetFileFormatArguments(), &policy,
                                                  &argument_error)) {
    TF_RUNTIME_ERROR("%s: %s", source.c_str(), argument_error.c_str());
    return false;
  }
  usd_scene_import::Problems problems;
  usd_mitsuba::SceneDescription scene;
  usd_mitsuba::ParseOptions parse;
  parse.source_path = base_path;
  parse.reader = [](const std::string& path, size_t max_bytes, std::string* bytes,
                    std::string* error) {
    return usd_scene_import::ReadLocalFile(path, max_bytes, bytes, error);
  };
  const bool ok = usd_mitsuba::ParseMitsubaScene(text, parse, &scene, &problems);
  // refuse: anything the conversion would drop or replace refuses the file.
  const bool kept = !ok || usd_scene_import::ApplyErrorPolicy(&problems, policy);
  usd_scene_import::PostProblems(problems, source);
  if (!ok || !kept) return false;

  UsdStageRefPtr stage = usd_scene_import::CreateSceneStage();
  usd_mitsuba::AuthorScene(scene, OptionsFromArguments(*layer), stage);
  return usd_scene_import::TransferStage(stage, layer);
}

bool UsdMitsubaFileFormat::WriteToString(const SdfLayer& layer, std::string* str,
                                         const std::string& comment) const {
  return usd_scene_import::WriteLayerAsUsda(layer, str, comment);
}

bool UsdMitsubaFileFormat::WriteToStream(const SdfSpecHandle& spec, std::ostream& out,
                                         size_t indent) const {
  return usd_scene_import::WriteSpecAsUsda(spec, out, indent);
}

bool UsdMitsubaFileFormat::WriteToFile(const SdfLayer&, const std::string& filePath,
                                       const std::string&, const FileFormatArguments&) const {
  usd_scene_import::PostWriteNotSupported("Mitsuba scenes", filePath);
  return false;
}

PXR_NAMESPACE_CLOSE_SCOPE
