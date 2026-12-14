# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20)

# A user-wide `vcpkg integrate install` adds vcpkg's MSBuild integration to every
# Visual Studio project unless the project opts out: include paths and a
# post-build step that copies vcpkg DLLs next to each target through PowerShell
# (applocal.ps1). The plugin takes its dependencies from the OpenUSD install, so
# neither is wanted, and the step depends on which PowerShell the machine has.
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
  list(APPEND CMAKE_VS_GLOBALS "VcpkgEnabled=false")
endif()

project(usd_mitsuba VERSION 1.0.0 LANGUAGES CXX)

# OpenUSD file format plugin that reads Mitsuba 3 scenes. Built on
# usd-scene-import-core (git submodule in external/core).

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(BUILD_TESTING "Build and register the tests (the Python tests need Python with OpenUSD)" ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/core/CMakeLists.txt")
  message(FATAL_ERROR "external/core is empty: run `git submodule update --init` "
                      "(usd-scene-import-core is a git submodule).")
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus)
  add_compile_definitions(NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

# The core: io (no OpenUSD) and usd libraries, pugixml, CMake helpers. It
# finds OpenUSD and stops with a clear message when OpenUSD has no MaterialX.
add_subdirectory(external/core)

# The plugin is built and tested against OpenUSD 26.08 (PXR_VERSION 2608).
if(DEFINED PXR_VERSION AND NOT PXR_VERSION STREQUAL "2608")
  message(WARNING "OpenUSD ${PXR_VERSION} found; usd-mitsuba is built and tested "
                  "with OpenUSD 26.08 (2608). Other releases may not build or load.")
endif()

# Parser and scene description: no OpenUSD.
add_library(usd_mitsuba_parser STATIC
  src/mitsuba/emitters.cpp
  src/mitsuba/exr_space.cpp
  src/mitsuba/interpret.cpp
  src/mitsuba/materials.cpp
  src/mitsuba/parser.cpp
  src/mitsuba/coating.cpp
  src/mitsuba/plastic.cpp
  src/mitsuba/shapes.cpp
  src/mitsuba/tree.cpp)
target_include_directories(usd_mitsuba_parser PUBLIC src)
target_link_libraries(usd_mitsuba_parser PUBLIC usd_scene_import_io PRIVATE usd_scene_import_pugixml)

# The plugin library with its plugInfo.json.
add_library(usdMitsuba SHARED
  src/mitsuba/author.cpp
  src/mitsuba/fileFormat.cpp)
target_include_directories(usdMitsuba PRIVATE src)
target_link_libraries(usdMitsuba PRIVATE usd_mitsuba_parser usd_scene_import_usd)
usd_scene_import_add_file_format_plugin(usdMitsuba
  "${CMAKE_CURRENT_SOURCE_DIR}/src/mitsuba/plugInfo.json.in" USD_MITSUBA_PLUGIN_DIR)

if(BUILD_TESTING)
  enable_testing()
  add_subdirectory(tests)
endif()
