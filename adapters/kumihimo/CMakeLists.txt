# SPDX-License-Identifier: Apache-2.0
# The Kumihimo host (GPU handoff policy §9): a Win32 example drawing an avatar
# through the GPU handoff and Kumihimo UI into one swapchain. Built only with
# TOON_ENABLE_KUMIHIMO and the Hydra adapter; never installed.
include(ToonOpenUSD)
toon_configure_openusd()
toon_configure_kumihimo_dependencies()

# The workspace UI is written in .kumihimo views (views/): checked by
# kumihimo_view before the panel builds and embedded into it; `--views <dir>`
# loads them from files instead.
set(TOON_KUMIHIMO_VIEWS
  "${CMAKE_CURRENT_SOURCE_DIR}/views/workspace.kumihimo"
  "${CMAKE_CURRENT_SOURCE_DIR}/views/theme.kumihimo")
set(embedded_views "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_views.hpp")
add_custom_command(OUTPUT "${embedded_views}"
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${embedded_views}"
    "-DINPUTS=${TOON_KUMIHIMO_VIEWS}"
    -P "${PROJECT_SOURCE_DIR}/cmake/ToonEmbedViews.cmake"
  DEPENDS ${TOON_KUMIHIMO_VIEWS} "${PROJECT_SOURCE_DIR}/cmake/ToonEmbedViews.cmake"
  VERBATIM)

# The panel: its runtime, views, text services (the builtin shaper with the
# compiled-in Inter and JetBrains Mono beside the placeholder face) and the
# smoke's comparison, shared by the host and the window-free panel test.
add_library(toon-kumihimo-panel STATIC
  src/panel.cpp
  src/text.cpp
  src/compare.cpp
  "${embedded_views}")
toon_configure_warnings(toon-kumihimo-panel)
target_include_directories(toon-kumihimo-panel PUBLIC src "${PROJECT_SOURCE_DIR}/adapters/viewport/src"
  PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(toon-kumihimo-panel PUBLIC
  kumihimo::core kumihimo::fonts_builtin kumihimo::default_fonts Toon::RenderWorld)
target_compile_features(toon-kumihimo-panel PUBLIC cxx_std_20)
target_compile_definitions(toon-kumihimo-panel PUBLIC NOMINMAX)
kumihimo_add_documents(toon-kumihimo-panel ROOT views FILES views/workspace.kumihimo)

add_executable(toon-kumihimo-host
  src/main.cpp
  src/checkerboard.cpp
  ../viewport/src/camera.cpp
  ../viewport/src/hydra_scene.cpp
  ../viewport/src/playback.cpp
  ../viewport/src/scene_counts.cpp
  ../viewport/src/skeleton_debug.cpp
  ../viewport/src/telemetry.cpp)
toon_configure_warnings(toon-kumihimo-host)
target_include_directories(toon-kumihimo-host PRIVATE
  "${PROJECT_SOURCE_DIR}/adapters/hydra2/tests"
  "${PROJECT_SOURCE_DIR}/adapters/viewport/src"
  "${PROJECT_SOURCE_DIR}/validation")
target_link_libraries(toon-kumihimo-host PRIVATE
  toon-kumihimo-panel toon-hydra2-runtime usdImaging usdSkel usdGeom usd Toon::RenderExtraction
  Toon::Vulkan Vulkan::Vulkan kumihimo::vulkan ole32)
target_compile_features(toon-kumihimo-host PRIVATE cxx_std_20)
target_compile_definitions(toon-kumihimo-host PRIVATE NOMINMAX
  _SILENCE_CXX20_OLD_SHARED_PTR_ATOMIC_SUPPORT_DEPRECATION_WARNING)
# The checkerboard behind the scene pane, which the host draws itself.
include(ToonShaders)
toon_add_shader_library(toon-kumihimo-host-shaders present/checkerboard.slang)
add_dependencies(toon-kumihimo-host toon-renderer-shaders toon-kumihimo-host-shaders)

# Kumihimo's SPIR-V beside the executable, with the checkerboard's; the host
# reads it and passes Kumihimo's words on.
add_custom_command(TARGET toon-kumihimo-host POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-shaders"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${TOON_KUMIHIMO_SHADERS}/primitive.vertex.spv"
    "${TOON_KUMIHIMO_SHADERS}/primitive.batch.spv"
    "${TOON_KUMIHIMO_SHADERS}/primitive.fragment.spv"
    "${TOON_KUMIHIMO_SHADERS}/primitive.image.spv"
    ${TOON_SHADER_SPVS}
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-shaders"
  VERBATIM)

# The licences of the Inter and JetBrains Mono faces compiled into the host.
list(GET TOON_KUMIHIMO_FONT_LICENSES 0 inter_license)
list(GET TOON_KUMIHIMO_FONT_LICENSES 1 mono_license)
add_custom_command(TARGET toon-kumihimo-host POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-fonts"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${inter_license}"
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-fonts/Inter-OFL.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${mono_license}"
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-fonts/JetBrainsMono-OFL.txt"
  VERBATIM)

if(TOON_BUILD_TESTS)
  toon_openusd_root(TOON_PXR_ROOT)
  add_executable(toon-kumihimo-panel-test tests/panel_test.cpp)
  toon_configure_warnings(toon-kumihimo-panel-test)
  target_link_libraries(toon-kumihimo-panel-test PRIVATE toon-kumihimo-panel)
  add_test(NAME toon-kumihimo-panel COMMAND toon-kumihimo-panel-test)
  set_tests_properties(toon-kumihimo-panel PROPERTIES LABELS "kumihimo")

  # A brief scripted run on a committed stage: under validation, presented
  # frames against the CPU composite of their capture. It needs a desktop
  # session and a presenting device, and reports SKIP without one.
  foreach(samples IN ITEMS 4 1)
    set(smoke toon-kumihimo-host-smoke)
    set(output smoke)
    if(samples EQUAL 1)
      string(APPEND smoke "-1x")
      string(APPEND output "-1x")
    endif()
    add_test(NAME ${smoke}
      COMMAND toon-kumihimo-host
        --shaders "${CMAKE_BINARY_DIR}/backend/vulkan/shaders"
        --kumihimo-shaders "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-shaders"
        --stage "${PROJECT_SOURCE_DIR}/adapters/hydra2/tests/skinning.usda"
        --width 640 --height 360 --samples ${samples}
        --smoke "${CMAKE_CURRENT_BINARY_DIR}/${output}")
    set_tests_properties(${smoke} PROPERTIES
      LABELS "gpu;handoff;kumihimo" SKIP_RETURN_CODE 77 RESOURCE_LOCK native_window
      ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${TOON_PXR_ROOT}/bin;PATH=path_list_prepend:${TOON_PXR_ROOT}/lib")
  endforeach()
endif()
