# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.24)

# The project's version is the one line of VERSION, X.Y.Z; editing it
# reconfigures. openstrata.toml's [project].version, which names the package
# `ost package` writes, must equal it (scripts/release_version.py).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" TOON_VERSION LIMIT_COUNT 1)
string(STRIP "${TOON_VERSION}" TOON_VERSION)
if(NOT TOON_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "VERSION must hold X.Y.Z, not '${TOON_VERSION}'")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(Toon
  VERSION ${TOON_VERSION}
  DESCRIPTION "toon — an OpenStrata renderer skeleton"
  LANGUAGES CXX)

include(GNUInstallDirs)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(ToonDependencies)
include(ToonInstall)
include(ToonWarnings)

option(TOON_ENABLE_VULKAN "Probe and link the Vulkan backend capability" ON)

# OST-facing build intent. `ost renderer view` asks for `hydra2` and
# `ost renderer viewport` for `viewport` without knowing the project-owned
# option names. A requested adapter is added to what the intent's own options
# enable, never the whole set: the `viewport-usd` intent enables the Hydra
# adapter itself, and `ost renderer viewport` asking for the viewport alone
# must not turn it off (ost report 07, Q1).
set(OST_RENDERER_ADAPTERS "" CACHE STRING
  "Semicolon-separated renderer adapters requested by OpenStrata")
option(TOON_ENABLE_HYDRA2 "Build the optional co-built OpenUSD Hydra 2 adapter"
  OFF)
option(TOON_ENABLE_VIEWPORT "Build the optional GLFW/Vulkan viewport adapter"
  OFF)
# The WebGPU backend on Dawn (WebGPU policy §2), Windows only; the headless
# runner offers it with --backend webgpu. Off by default: no other intent,
# and not the published package, links Dawn.
option(TOON_ENABLE_WEBGPU "Build the optional WebGPU backend on Dawn" OFF)
option(TOON_ENABLE_AVATAR_STATE "Build the optional avatar runtime state consumer" OFF)
option(TOON_MMD_RUNTIME_VIEWPORT "Build the optional live MMD physics viewport host" OFF)
option(TOON_VRM_RUNTIME_VIEWPORT "Build the optional live VRM motion/spring viewport host" OFF)
# The Kumihimo example host (GPU handoff policy §9): Win32, with the Hydra
# adapter and the Vulkan backend; fetches a pinned Kumihimo. Never installed.
option(TOON_ENABLE_KUMIHIMO "Build the Kumihimo example host" OFF)
# The same host playing a live VRM avatar (GPU handoff policy §14), on the
# session package scripts/pull_avatar_session.py pulled. Never installed.
option(TOON_KUMIHIMO_VRM "Build the Kumihimo host of live VRM avatars" OFF)
# Live MMD avatars with physics, on their session package and the Jolt SDK of
# scripts/build_jolt_sdk.py. The two packages cannot be used together.
option(TOON_KUMIHIMO_MMD "Build the Kumihimo host of live MMD avatars" OFF)
option(TOON_AVATAR_RUNTIME_PROVIDERS
  "Build the Hydra host check over real usd-avatar-runtime VRM providers" OFF)
option(TOON_MMD_UV_PROVIDER_TEST
  "Build the opt-in generated MMD/runtime resident UV composition check" OFF)
option(TOON_MMD_AVATAR_PROVIDER_TEST
  "Build the opt-in generated MMD/Jolt resident deformation composition check" OFF)
if("hydra2" IN_LIST OST_RENDERER_ADAPTERS)
  set(TOON_ENABLE_HYDRA2 ON CACHE BOOL
    "Build the optional co-built OpenUSD Hydra 2 adapter" FORCE)
endif()
if("viewport" IN_LIST OST_RENDERER_ADAPTERS)
  set(TOON_ENABLE_VIEWPORT ON CACHE BOOL
    "Build the optional GLFW/Vulkan viewport adapter" FORCE)
endif()
option(TOON_BUILD_TESTS "Build renderer contract and install-tree tests" ON)
if(TOON_MMD_RUNTIME_VIEWPORT AND NOT (TOON_ENABLE_HYDRA2 AND TOON_ENABLE_VIEWPORT AND TOON_ENABLE_AVATAR_STATE))
  message(FATAL_ERROR "TOON_MMD_RUNTIME_VIEWPORT requires Hydra, viewport and avatar state options")
endif()
if(TOON_VRM_RUNTIME_VIEWPORT AND NOT (TOON_ENABLE_HYDRA2 AND TOON_ENABLE_VIEWPORT AND TOON_ENABLE_AVATAR_STATE))
  message(FATAL_ERROR "TOON_VRM_RUNTIME_VIEWPORT requires Hydra, viewport and avatar state options")
endif()
if(TOON_KUMIHIMO_VRM OR TOON_KUMIHIMO_MMD)
  if(TOON_KUMIHIMO_VRM AND TOON_KUMIHIMO_MMD)
    message(FATAL_ERROR "TOON_KUMIHIMO_VRM and TOON_KUMIHIMO_MMD need session packages that cannot be used together")
  endif()
  if(NOT (TOON_ENABLE_HYDRA2 AND TOON_ENABLE_KUMIHIMO AND TOON_ENABLE_AVATAR_STATE))
    message(FATAL_ERROR "The Kumihimo hosts of live avatars require Hydra, Kumihimo and avatar state options")
  endif()
  include(ToonAvatarSession)
  if(TOON_KUMIHIMO_VRM)
    toon_use_avatar_session(vrm)
  else()
    toon_use_avatar_session(mmd)
  endif()
endif()
if(TOON_MMD_UV_PROVIDER_TEST AND (NOT TOON_ENABLE_HYDRA2 OR NOT TOON_BUILD_TESTS))
  message(FATAL_ERROR "TOON_MMD_UV_PROVIDER_TEST requires TOON_ENABLE_HYDRA2 and TOON_BUILD_TESTS")
endif()
if(TOON_MMD_AVATAR_PROVIDER_TEST AND (NOT TOON_ENABLE_HYDRA2 OR NOT TOON_BUILD_TESTS))
  message(FATAL_ERROR "TOON_MMD_AVATAR_PROVIDER_TEST requires TOON_ENABLE_HYDRA2 and TOON_BUILD_TESTS")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(TOON_BUILD_TESTS)
  include(CTest)
endif()

toon_configure_dependencies()

add_subdirectory(core/render-world)
add_subdirectory(core/render-extraction)
add_subdirectory(backend/shared)
add_subdirectory(backend/vulkan)
if(TOON_ENABLE_WEBGPU)
  add_subdirectory(backend/webgpu)
endif()
if(TOON_ENABLE_AVATAR_STATE)
  add_subdirectory(adapters/fast)
endif()
add_subdirectory(adapters/headless)
if(TOON_ENABLE_HYDRA2)
  add_subdirectory(adapters/hydra2)
  target_compile_definitions(toon-headless PRIVATE TOON_HAS_HYDRA2=1)
endif()
if(TOON_ENABLE_VIEWPORT)
  add_subdirectory(adapters/viewport)
endif()
if(TOON_ENABLE_KUMIHIMO)
  if(NOT TOON_ENABLE_HYDRA2)
    message(FATAL_ERROR "TOON_ENABLE_KUMIHIMO needs the Hydra adapter (TOON_ENABLE_HYDRA2)")
  endif()
  add_subdirectory(adapters/kumihimo)
endif()

if(TOON_BUILD_TESTS)
  add_subdirectory(validation)
endif()

toon_install_renderer()
