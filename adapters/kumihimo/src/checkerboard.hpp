// SPDX-License-Identifier: Apache-2.0
// The checkerboard behind the scene pane, as the present session composites
// it: cells from the scene's top-left corner, drawn into the host's render
// pass before Kumihimo blends the product over it.
#pragma once

#include "compare.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

namespace toon_kumihimo {

class Checkerboard {
public:
  // Throws when the device rejects the pipeline.
  Checkerboard(VkDevice device, VkRenderPass pass, const std::vector<std::uint32_t>& vertex,
      const std::vector<std::uint32_t>& fragment);
  ~Checkerboard();
  Checkerboard(const Checkerboard&) = delete;
  Checkerboard& operator=(const Checkerboard&) = delete;

  // Inside the render pass, whose framebuffer is `target` pixels.
  void Record(VkCommandBuffer commands, VkExtent2D target, const PixelRect& region,
      const Toon::CompositeBackground& background) const;

private:
  void Destroy();

  VkDevice device_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace toon_kumihimo
