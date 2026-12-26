// SPDX-License-Identifier: Apache-2.0
// The pass that draws the shared shadow views into a handed-off slot's
// preview image (GPU handoff policy §13). Private to backend/vulkan.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include <vulkan/vulkan.h>

#include <toon/extraction.hpp>

#include "vulkan_scene.hpp"

namespace Toon::vulkan_internal {

// Tiles on a side of the preview image: one for each view a frame can have.
constexpr std::uint32_t kPreviewTiles = 2;
static_assert(kPreviewTiles * kPreviewTiles == kShadowViewCapacity);

class ShadowPreviewRenderer {
public:
  // Made when a host first asks for previews, so one that never does
  // creates nothing.
  bool Initialize(VkDevice device, const std::string& vertex,
      const std::string& fragment, std::string& error);
  [[nodiscard]] bool ready() const { return pipeline_ != VK_NULL_HANDLE; }
  // Points the tiles at the map's layers after a rebuild. No frame that
  // draws a preview may be in flight.
  void Update(const ShadowMap& shadow);
  // Draws each of the frame's views into its tile of `target`, a colour
  // attachment of two by two tiles of `tile` texels a side; a tile without
  // a view is left transparent. After ShadowMap::Record, outside any other
  // rendering.
  void Record(VkCommandBuffer command, VkImageView target, std::uint32_t tile,
      const ShadowMap& shadow) const;
  void Destroy();

private:
  VkDevice device_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  // One per layer of the shadow map.
  std::array<VkDescriptorSet, kShadowViewCapacity> sets_{};
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  // ShadowMap::rebuilds when the sets were written.
  std::uint64_t rebuilds_ = 0;
};

} // namespace Toon::vulkan_internal
