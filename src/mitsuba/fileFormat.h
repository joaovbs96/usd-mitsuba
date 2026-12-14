// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// SdfFileFormat plugin that reads Mitsuba 3 scenes into USD layer data.
// Import only: Mitsuba files are never written.

#ifndef USD_MITSUBA_FILE_FORMAT_H
#define USD_MITSUBA_FILE_FORMAT_H

#include <iosfwd>
#include <string>

#include <pxr/base/tf/staticTokens.h>
#include <pxr/pxr.h>
#include <pxr/usd/sdf/fileFormat.h>

PXR_NAMESPACE_OPEN_SCOPE

// Target is "usd": UsdStage opens every layer, and Pcp every reference and
// payload, with ":SDF_FORMAT_ARGS:target=usd", and Sdf only finds a format
// whose target matches.
// clang-format off
#define USD_MITSUBA_FILE_FORMAT_TOKENS \
    ((Id, "mitsuba"))                  \
    ((Version, "0.1"))                 \
    ((Target, "usd"))                  \
    ((Extension, "xml"))
// clang-format on

TF_DECLARE_PUBLIC_TOKENS(UsdMitsubaFileFormatTokens, USD_MITSUBA_FILE_FORMAT_TOKENS);

TF_DECLARE_WEAK_AND_REF_PTRS(UsdMitsubaFileFormat);

class UsdMitsubaFileFormat : public SdfFileFormat {
 public:
  // The format is chosen by extension only and OpenUSD does not call CanRead
  // when a layer is opened by path, so this cannot decline a file: the check
  // that matters is in Read. Here: true for .xml files whose first bytes look
  // like a Mitsuba scene.
  bool CanRead(const std::string& file) const override;

  // Parses the whole file, authors the scene into a stage and transfers it
  // into `layer`. A file whose root element is not <scene> fails with an error
  // message. File format arguments (all optional; none changes which files are
  // read):
  //   mitsubaSourceUpAxis=Y|Z            up axis of the source (default Y)
  //   mitsubaSourceMetersPerUnit=<n>     metres per source unit (default 1)
  //   mitsubaConvertAxes=0|1             0: the stage declares the source's axis
  //                                      and unit instead of converting (default 1)
  bool Read(SdfLayer* layer, const std::string& resolvedPath, bool metadataOnly) const override;
  bool ReadFromString(SdfLayer* layer, const std::string& str) const override;

  // Text output through the usda format (usdcat, ExportToString).
  bool WriteToString(const SdfLayer& layer, std::string* str,
                     const std::string& comment = std::string()) const override;
  bool WriteToStream(const SdfSpecHandle& spec, std::ostream& out, size_t indent) const override;

  // Writing Mitsuba scenes is not supported: posts an error and returns false.
  bool WriteToFile(const SdfLayer& layer, const std::string& filePath,
                   const std::string& comment = std::string(),
                   const FileFormatArguments& args = FileFormatArguments()) const override;

 protected:
  SDF_FILE_FORMAT_FACTORY_ACCESS;

  UsdMitsubaFileFormat();
  ~UsdMitsubaFileFormat() override;

 private:
  // `base_path` is the resolved path of the file (empty for text), the base
  // of relative <include> and mesh paths.
  bool ReadText(SdfLayer* layer, const std::string& text, const std::string& source,
                const std::string& base_path) const;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif  // USD_MITSUBA_FILE_FORMAT_H
