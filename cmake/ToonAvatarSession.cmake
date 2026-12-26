# SPDX-License-Identifier: Apache-2.0
# A published usd-avatar-runtime session (GPU handoff policy §14): the folders
# scripts/pull_avatar_session.py fills, derived from the same pins, put in
# front of CMAKE_PREFIX_PATH. Downloads nothing.
set(TOON_AVATAR_SESSION_PINS "${PROJECT_SOURCE_DIR}/adapters/viewport/avatar-session-pins.json")
# The commit scripts/build_jolt_sdk.py builds, which names its prefix.
set(TOON_JOLT_SDK_COMMIT 23dadd0e603f1b321142d4c74df07fce85064989)

# SESSION is a key of the pins, `vrm` or `mmd`. Sets CMAKE_PREFIX_PATH,
# TOON_AVATAR_RUNTIME_INCLUDE_DIR and TOON_AVATAR_SESSION_VERSION for the
# caller, or stops with the command that pulls what is missing.
function(toon_use_avatar_session SESSION)
  set(TOON_AVATAR_SESSION_ROOT "${PROJECT_SOURCE_DIR}/build/avatar-session" CACHE PATH
    "Where scripts/pull_avatar_session.py placed the avatar sessions")
  set(TOON_AVATAR_SESSION_TARGET "cy2026-windows-x86_64-py313-usd" CACHE STRING
    "The avatar session packages' target")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TOON_AVATAR_SESSION_PINS}")
  file(READ "${TOON_AVATAR_SESSION_PINS}" pins)
  string(JSON version GET "${pins}" "${SESSION}" version)
  string(JSON count LENGTH "${pins}" "${SESSION}" libraries)
  math(EXPR last "${count} - 1")
  set(prefixes "")
  foreach(index RANGE ${last})
    string(JSON id GET "${pins}" "${SESSION}" libraries ${index} id)
    string(JSON digest ERROR_VARIABLE unpinned GET "${pins}" "${SESSION}" libraries ${index}
      targets "${TOON_AVATAR_SESSION_TARGET}" digest)
    if(unpinned)
      message(FATAL_ERROR "${id} has no pin for ${TOON_AVATAR_SESSION_TARGET}")
    endif()
    string(REPLACE "sha256:" "" digest "${digest}")
    set(prefix "${TOON_AVATAR_SESSION_ROOT}/${id}/${digest}")
    if(NOT IS_DIRECTORY "${prefix}")
      message(FATAL_ERROR "The pinned ${id} is not in ${TOON_AVATAR_SESSION_ROOT}. Pull it with:\n"
        "  python scripts/pull_avatar_session.py ${SESSION} --target ${TOON_AVATAR_SESSION_TARGET}"
        " --out \"${TOON_AVATAR_SESSION_ROOT}\"")
    endif()
    list(APPEND prefixes "${prefix}")
  endforeach()
  # The MMD session's physics also needs a Jolt SDK, which has no package.
  if(SESSION STREQUAL "mmd")
    set(TOON_JOLT_SDK_ROOT "${PROJECT_SOURCE_DIR}/build/jolt-sdk" CACHE PATH
      "Where scripts/build_jolt_sdk.py placed the Jolt SDK")
    set(jolt "${TOON_JOLT_SDK_ROOT}/${TOON_JOLT_SDK_COMMIT}")
    if(NOT IS_DIRECTORY "${jolt}")
      message(FATAL_ERROR "The Jolt SDK is not in ${TOON_JOLT_SDK_ROOT}. Build it with:\n"
        "  python scripts/build_jolt_sdk.py --out \"${TOON_JOLT_SDK_ROOT}\"")
    endif()
    list(APPEND prefixes "${jolt}")
  endif()
  # The session package comes first in the pins and carries the C headers.
  list(GET prefixes 0 session)
  set(CMAKE_PREFIX_PATH "${prefixes};${CMAKE_PREFIX_PATH}" PARENT_SCOPE)
  set(TOON_AVATAR_RUNTIME_INCLUDE_DIR "${session}/include" CACHE PATH
    "Directory containing the experimental usd-avatar-runtime C headers" FORCE)
  set(TOON_AVATAR_SESSION_VERSION "${version}" PARENT_SCOPE)
endfunction()
