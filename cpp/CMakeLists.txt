# Copyright (C) 2020 - <t753github@gmail.com>
# This file is subject to the license terms in the LICENSE file
# found in the top-level directory of this distribution.
#
# Builds the `cppast_autopxd` tool (C/C++ header -> Cython .pxd generator)
# against a locally-cloned cppast. See bootstrap.sh / README_macos.md.

cmake_minimum_required(VERSION 3.16)
project(autopxd VERSION 0.0.2 LANGUAGES CXX)

# --- locate the cppast sources (cloned by bootstrap.sh into .deps/cppast) -----
# When absent (e.g. a plain `pip install` via scikit-build), fall back to
# fetching cppast with FetchContent so no manual bootstrap step is needed.
set(CPPAST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps/cppast"
    CACHE PATH "Path to a cppast source checkout")
set(CPPAST_GIT_REPOSITORY "https://github.com/foonathan/cppast.git"
    CACHE STRING "cppast repository used when CPPAST_DIR does not exist")
set(CPPAST_GIT_TAG "main"
    CACHE STRING "cppast git branch/tag/sha used when fetching")
# Fixes cppast itself needs, as a patch because upstream is what gets cloned:
# a crash and three endless loops on real headers (FEASIBILITY.md #76).
set(CPPAST_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/cppast.patch")
set(CPPAST_APPLY_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch.cmake")
set(CPPAST_FETCH_AVAILABLE FALSE)
if(NOT EXISTS "${CPPAST_DIR}/CMakeLists.txt")
  include(FetchContent)
  message(STATUS "cppast not found at ${CPPAST_DIR}; fetching "
                 "${CPPAST_GIT_REPOSITORY} @ ${CPPAST_GIT_TAG}")
  FetchContent_Declare(cppast_src
      GIT_REPOSITORY "${CPPAST_GIT_REPOSITORY}"
      GIT_TAG "${CPPAST_GIT_TAG}"
      GIT_SHALLOW TRUE
      PATCH_COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
                    "-DPATCH=${CPPAST_PATCH}" -P "${CPPAST_APPLY_PATCH}")
  set(CPPAST_FETCH_AVAILABLE TRUE)
else()
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CPPAST_DIR}"
                          "-DPATCH=${CPPAST_PATCH}" -P "${CPPAST_APPLY_PATCH}")
endif()

# --- point cppast at the right libclang ---------------------------------------
# cppast's external/external.cmake discovers libclang via llvm-config. Homebrew's
# llvm is keg-only (its llvm-config is not on PATH), so hand cppast the explicit
# binary. IMPORTANT: do NOT set LLVM_VERSION_EXPLICIT — that code path in cppast
# skips libclang header/lib discovery and breaks with "clang-c/Index.h not found".
if(NOT DEFINED LLVM_CONFIG_BINARY)
  if(APPLE AND EXISTS "/opt/homebrew/opt/llvm/bin/llvm-config")
    set(LLVM_CONFIG_BINARY "/opt/homebrew/opt/llvm/bin/llvm-config" CACHE FILEPATH "")
  elseif(APPLE AND EXISTS "/usr/local/opt/llvm/bin/llvm-config")
    set(LLVM_CONFIG_BINARY "/usr/local/opt/llvm/bin/llvm-config" CACHE FILEPATH "")
  endif()
endif()

# MSVC's STL static_asserts a minimum Clang (error STL1000; Visual Studio 18
# wants Clang 22), so clang++ against a newer Visual Studio cannot compile a
# single <vector>. This is the STL's own switch for skipping that check; set
# before cppast is added so its sources and tiny-process-library's get it
# too. main.cpp defines the same macro for the headers the tool parses.
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_definitions(_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH)
endif()

# We don't need cppast's own CLI tool (it pulls in cxxopts); we vendor cxxopts.
set(build_tool OFF CACHE BOOL "" FORCE)

# Bring in cppast as a subproject. Because it is not the top-level project, its
# own tests/examples are skipped automatically; we only build the `cppast` lib.
if(CPPAST_FETCH_AVAILABLE)
  FetchContent_MakeAvailable(cppast_src)
else()
  add_subdirectory("${CPPAST_DIR}" "${CMAKE_BINARY_DIR}/cppast-build" EXCLUDE_FROM_ALL)
endif()

# cppast's bundled tiny-process-library pins a raw `-std=c++11` compile
# option, which lands AFTER the standard flag CMake emits and therefore
# wins. MSVC's STL requires C++14+, so building with clang++ on Windows
# explodes inside <xutility>. Strip the pinned flag and express the
# requirement as a compile feature instead (harmless elsewhere).
if(TARGET tiny-process-library)
  get_target_property(_tpl_opts tiny-process-library COMPILE_OPTIONS)
  if(_tpl_opts)
    list(REMOVE_ITEM _tpl_opts "-std=c++11")
    set_target_properties(tiny-process-library PROPERTIES
        COMPILE_OPTIONS "${_tpl_opts}")
  endif()
  target_compile_features(tiny-process-library PRIVATE cxx_std_14)
endif()

# --- optional Doxygen-XML doc-comment support (heavy, Qt-based; OFF) -----------
option(USE_DOXYGEN "enable Doxygen XML doc-comment support (needs doxy_parser)" OFF)

# --- the tool -----------------------------------------------------------------
add_executable(cppast_autopxd main.cpp)
target_compile_features(cppast_autopxd PRIVATE cxx_std_14)

target_include_directories(cppast_autopxd PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/compat"   # vendored cxxopts.hpp + cppast_config.h shim
    "${CMAKE_CURRENT_SOURCE_DIR}/doxy_parser/doxmlparser/include"  # doxmlintf.h (header-only)
    "${CMAKE_CURRENT_SOURCE_DIR}")

# `cppast` propagates its include dirs and libclang (link + headers) transitively.
target_link_libraries(cppast_autopxd PRIVATE cppast)

if(USE_DOXYGEN)
  target_compile_definitions(cppast_autopxd PRIVATE USE_DOXYGEN)
  add_subdirectory(doxy_parser)
  target_link_libraries(cppast_autopxd PRIVATE doxmlparser)
endif()

if(SKBUILD)
  # scikit-build install: the binary lands inside the wheel's
  # cppast_autopxd_native package (setup.py sets cmake_install_dir).
  install(TARGETS cppast_autopxd RUNTIME DESTINATION ".")
else()
  # Put the binary at the repo root so the docs/run_tests.sh
  # `./cppast_autopxd` invocations work regardless of the build directory.
  # (gitignored.)
  set_target_properties(cppast_autopxd PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
