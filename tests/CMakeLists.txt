# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

# --- Parser unit tests (no OpenUSD) --------------------------------------------
add_executable(usd_mitsuba_parser_tests unit/parser_tests.cpp)
add_executable(usd_mitsuba_shape_tests unit/shape_tests.cpp)
add_executable(usd_mitsuba_emitter_tests unit/emitter_tests.cpp)
add_executable(usd_mitsuba_material_tests unit/material_tests.cpp)
foreach(_t usd_mitsuba_parser_tests usd_mitsuba_shape_tests usd_mitsuba_emitter_tests
         usd_mitsuba_material_tests)
  target_include_directories(${_t} PRIVATE
    "${USD_SCENE_IMPORT_CORE_DIR}/tests" "${CMAKE_CURRENT_SOURCE_DIR}/../src")
  target_link_libraries(${_t} PRIVATE usd_mitsuba_parser)
endforeach()
add_test(NAME mitsuba_parser COMMAND usd_mitsuba_parser_tests)
add_test(NAME mitsuba_shapes COMMAND usd_mitsuba_shape_tests)
add_test(NAME mitsuba_emitters COMMAND usd_mitsuba_emitter_tests)
add_test(NAME mitsuba_materials COMMAND usd_mitsuba_material_tests)

# --- Plugin tests (Python + OpenUSD) -------------------------------------------
# The plugin is loaded from the build tree. Tests run on the OpenUSD the plugin
# was built against.
# The core's mesh readers use zlib when it was found: the C++ tests and the
# plugin run on the same zlib.
set(_zlib_dir "")
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
  usd_scene_import_zlib_runtime_dir(_zlib_dir)
endif()
set(_zlib_env "")
if(_zlib_dir)
  set(_zlib_env "PATH=path_list_prepend:${_zlib_dir}")
  set_tests_properties(mitsuba_parser mitsuba_shapes mitsuba_emitters mitsuba_materials PROPERTIES ENVIRONMENT_MODIFICATION
    "${_zlib_env}")
endif()

usd_scene_import_add_python_tests(
  PREFIX mitsuba_
  TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/python"
  DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data"
  PLUGIN_DIRS "${USD_MITSUBA_PLUGIN_DIR}"
  ENVIRONMENT
    "USD_SCENE_IMPORT_TEST_SCENES=set:${USD_SCENE_IMPORT_TEST_SCENES}" ${_zlib_env})

# --- Regression suite (Python + OpenUSD, label "regression") ------------------
# Small synthetic scenes in regression/scenes, each converted and compared with
# regression/golden/<scene>.usda, plus targeted checks (see CONTRIBUTING.md).
usd_scene_import_add_python_tests(
  PREFIX mitsuba_regression_
  TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/regression"
  DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/regression/scenes"
  PLUGIN_DIRS "${USD_MITSUBA_PLUGIN_DIR}"
  ENVIRONMENT ${_zlib_env})
file(GLOB _regression_tests RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/regression"
     "${CMAKE_CURRENT_SOURCE_DIR}/regression/test_*.py")
foreach(_file ${_regression_tests})
  get_filename_component(_name "${_file}" NAME_WE)
  if(TEST mitsuba_regression_${_name})
    set_tests_properties(mitsuba_regression_${_name} PROPERTIES LABELS regression)
  endif()
endforeach()

# --- Documentation examples (Python + OpenUSD) ---------------------------------
# The code blocks of README.md and docs/*.md equal the files in examples/, and
# the examples run (see tests/docs/test_examples.py).
usd_scene_import_add_python_tests(
  PREFIX mitsuba_docs_
  TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/docs"
  DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.."
  PLUGIN_DIRS "${USD_MITSUBA_PLUGIN_DIR}"
  ENVIRONMENT ${_zlib_env})
