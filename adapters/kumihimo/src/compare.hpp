// SPDX-License-Identifier: Apache-2.0
// The Kumihimo host's smoke comparison (GPU handoff policy §10): a presented
// swapchain image against the CPU composite of the same frame's product,
// source-over in linear light onto the host's background and encoded as the
// sRGB swapchain encodes it. A saved capture is that composite. Only the scene region outside its toolbar
// is compared; the inspector is not part of the renderer's product.
#pragma once

#include <toon/backend.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace toon_kumihimo {

// Pixels [x0, x1) x [y0, y1).
struct PixelRect {
  std::uint32_t x0 = 0;
  std::uint32_t y0 = 0;
  std::uint32_t x1 = 0;
  std::uint32_t y1 = 0;
};

struct Comparison {
  std::uint64_t pixels = 0;
  // The largest absolute difference of an 8-bit sRGB channel, and where.
  std::uint32_t max_difference = 0;
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t channel = 0;
  // Pixels whose channels all match exactly.
  std::uint64_t exact = 0;
};

// `presented` is tightly packed 8-bit sRGB, BGRA when `bgra`, top row first.
// `background` lies behind the product, a checkerboard's cells starting at
// the region's top-left corner. `region` places the
// unscaled product in the swapchain; `excluded` masks the scene toolbar.
[[nodiscard]] Comparison CompareComposite(const std::vector<std::uint8_t>& presented,
    std::uint32_t width, std::uint32_t height, bool bgra,
    const Toon::ColorProduct& product, const Toon::CompositeBackground& background,
    const PixelRect& region, const PixelRect& excluded);

// `product` over `background` as the window shows it, without its UI: tightly
// packed 8-bit sRGB RGBA, top row first.
[[nodiscard]] std::vector<std::uint8_t> Composite(
    const Toon::ColorProduct& product, const Toon::CompositeBackground& background);

// A binary PPM of the presented image, for inspection.
void WritePpm(const std::string& path, const std::vector<std::uint8_t>& presented,
    std::uint32_t width, std::uint32_t height, bool bgra);

} // namespace toon_kumihimo
