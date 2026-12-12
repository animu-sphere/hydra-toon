# SPDX-License-Identifier: Apache-2.0
# The Kumihimo host (GPU handoff policy §9): a Win32 example drawing an avatar
# through the GPU handoff and Kumihimo UI into one swapchain. Built only with
# TOON_ENABLE_KUMIHIMO and the Hydra adapter; never installed.
include(ToonOpenUSD)
toon_configure_openusd()
toon_configure_kumihimo_dependencies()

add_executable(toon-kumihimo-host
  src/main.cpp
  src/panel.cpp
  src/compare.cpp
  ../viewport/src/camera.cpp)
toon_configure_warnings(toon-kumihimo-host)
target_include_directories(toon-kumihimo-host PRIVATE
  "${PROJECT_SOURCE_DIR}/adapters/hydra2/tests"
  "${PROJECT_SOURCE_DIR}/adapters/viewport/src"
  "${PROJECT_SOURCE_DIR}/validation")
target_link_libraries(toon-kumihimo-host PRIVATE
  toon-hydra2-runtime usdImaging usdGeom usd Toon::Vulkan Vulkan::Vulkan
  kumihimo::vulkan)
target_compile_features(toon-kumihimo-host PRIVATE cxx_std_20)
target_compile_definitions(toon-kumihimo-host PRIVATE NOMINMAX
  _SILENCE_CXX20_OLD_SHARED_PTR_ATOMIC_SUPPORT_DEPRECATION_WARNING)
add_dependencies(toon-kumihimo-host toon-renderer-shaders)

# Kumihimo's SPIR-V beside the executable; the host reads it and passes the
# words to Kumihimo.
add_custom_command(TARGET toon-kumihimo-host POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-shaders"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${TOON_KUMIHIMO_SHADERS}/primitive.vertex.spv"
    "${TOON_KUMIHIMO_SHADERS}/primitive.batch.spv"
    "${TOON_KUMIHIMO_SHADERS}/primitive.fragment.spv"
    "${TOON_KUMIHIMO_SHADERS}/primitive.image.spv"
    "$<TARGET_FILE_DIR:toon-kumihimo-host>/kumihimo-shaders"
  VERBATIM)

if(TOON_BUILD_TESTS)
  toon_openusd_root(TOON_PXR_ROOT)
  add_executable(toon-kumihimo-panel-test
    tests/panel_test.cpp src/panel.cpp src/compare.cpp)
  toon_configure_warnings(toon-kumihimo-panel-test)
  target_include_directories(toon-kumihimo-panel-test PRIVATE src)
  target_link_libraries(toon-kumihimo-panel-test PRIVATE kumihimo::core Toon::RenderWorld)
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
