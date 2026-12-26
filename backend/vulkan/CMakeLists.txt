add_library(toon-render-vulkan STATIC
  vulkan_backend.cpp
  vulkan_handoff.cpp
  vulkan_present.cpp)
toon_configure_warnings(toon-render-vulkan)
add_library(Toon::Vulkan ALIAS toon-render-vulkan)
set_target_properties(toon-render-vulkan PROPERTIES EXPORT_NAME Vulkan)
target_include_directories(toon-render-vulkan PUBLIC
  "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(toon-render-vulkan PUBLIC Toon::RenderExtraction)
target_compile_features(toon-render-vulkan PUBLIC cxx_std_20)
if(TOON_WITH_VULKAN)
  target_sources(toon-render-vulkan PRIVATE vulkan_overlay.cpp vulkan_scene.cpp vulkan_composite.cpp
    vulkan_shadow_preview.cpp)
  target_link_libraries(toon-render-vulkan PRIVATE Vulkan::Vulkan Toon::BackendShared)
  target_compile_definitions(toon-render-vulkan PRIVATE TOON_HAS_VULKAN=1)

  include(ToonShaders)
  toon_add_shader_library(toon-renderer-shaders
    scene/mesh.slang
    preview/preview_surface.slang
    mtoon/mtoon.slang
    mtoon/mtoon_transparent.slang
    mtoon/mtoon_outline.slang
    mmd/mmd.slang
    mmd/mmd_transparent.slang
    mmd/mmd_outline.slang
    scene/shadow.slang
    present/overlay.slang
    present/composite.slang
    present/shadow_preview.slang
    INCLUDES bindings/bindings.slang bindings/bindings_vulkan.slang
      bindings/bindings_webgpu.slang common/skinning.slang
      common/surface_common.slang mtoon/mtoon_common.slang
      mmd/mmd_common.slang preview/preview_common.slang)
  set(TOON_SHADER_SPVS "${TOON_SHADER_SPVS}" PARENT_SCOPE)
endif()
