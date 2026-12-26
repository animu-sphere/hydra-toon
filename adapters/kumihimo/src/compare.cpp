// SPDX-License-Identifier: Apache-2.0
#include "compare.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace toon_kumihimo {
namespace {

double Encode(double linear) {
  linear = std::clamp(linear, 0.0, 1.0);
  return linear <= 0.0031308 ? linear * 12.92
                             : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
}

std::uint32_t Quantize(double encoded) {
  return static_cast<std::uint32_t>(std::floor(encoded * 255.0 + 0.5));
}

// The background behind pixel (x, y) of the scene.
const Toon::Float3& Behind(const Toon::CompositeBackground& background, std::uint32_t x, std::uint32_t y) {
  const bool alternate = background.checkerboard &&
      ((x / background.checker_size + y / background.checker_size) & 1U) != 0;
  return alternate ? background.alternate : background.color;
}

// Premultiplied source-over in linear light, as Kumihimo blends.
std::uint32_t Over(const std::uint8_t* source, const Toon::Float3& behind, std::uint32_t channel) {
  const float value = channel == 0 ? behind.x : channel == 1 ? behind.y : behind.z;
  return Quantize(Encode(source[channel] / 255.0 + value * (1.0 - source[3] / 255.0)));
}

bool Complete(const Toon::ColorProduct& product) {
  return product.row_pitch >= static_cast<std::uint64_t>(product.width) * 4 &&
         product.payload.size() >= static_cast<std::size_t>(product.row_pitch) * product.height;
}

} // namespace

std::vector<std::uint8_t> Composite(
    const Toon::ColorProduct& product, const Toon::CompositeBackground& background) {
  if (!Complete(product)) throw std::runtime_error("the product to composite is incomplete");
  std::vector<std::uint8_t> image(static_cast<std::size_t>(product.width) * product.height * 4, 255);
  std::uint8_t* out = image.data();
  for (std::uint32_t y = 0; y < product.height; ++y) {
    for (std::uint32_t x = 0; x < product.width; ++x, out += 4) {
      const std::uint8_t* source =
          product.payload.data() + static_cast<std::size_t>(y) * product.row_pitch + x * 4;
      for (std::uint32_t c = 0; c < 3; ++c)
        out[c] = static_cast<std::uint8_t>(Over(source, Behind(background, x, y), c));
    }
  }
  return image;
}

Comparison CompareComposite(const std::vector<std::uint8_t>& presented,
    std::uint32_t width, std::uint32_t height, bool bgra,
    const Toon::ColorProduct& product, const Toon::CompositeBackground& background,
    const PixelRect& region, const PixelRect& excluded) {
  if (region.x0 >= region.x1 || region.y0 >= region.y1 ||
      region.x1 > width || region.y1 > height ||
      product.width != region.x1 - region.x0 || product.height != region.y1 - region.y0 ||
      !Complete(product) ||
      presented.size() < static_cast<std::size_t>(width) * height * 4) {
    throw std::runtime_error("the presented image and the product differ in extent");
  }
  Comparison result;
  for (std::uint32_t y = region.y0; y < region.y1; ++y) {
    for (std::uint32_t x = region.x0; x < region.x1; ++x) {
      if (x >= excluded.x0 && x < excluded.x1 && y >= excluded.y0 && y < excluded.y1) {
        continue;
      }
      const std::uint8_t* source =
          product.payload.data() + static_cast<std::size_t>(y - region.y0) * product.row_pitch +
          (x - region.x0) * 4;
      const std::uint8_t* shown =
          presented.data() + (static_cast<std::size_t>(y) * width + x) * 4;
      const Toon::Float3& behind = Behind(background, x - region.x0, y - region.y0);
      bool exact = true;
      for (std::uint32_t c = 0; c < 3; ++c) {
        const std::uint32_t expected = Over(source, behind, c);
        const std::uint32_t actual = shown[bgra ? 2 - c : c];
        const std::uint32_t difference =
            expected > actual ? expected - actual : actual - expected;
        if (difference != 0) exact = false;
        if (difference > result.max_difference) {
          result.max_difference = difference;
          result.x = x;
          result.y = y;
          result.channel = c;
        }
      }
      ++result.pixels;
      if (exact) ++result.exact;
    }
  }
  return result;
}

void WritePpm(const std::string& path, const std::vector<std::uint8_t>& presented,
    std::uint32_t width, std::uint32_t height, bool bgra) {
  std::ofstream out(path, std::ios::binary);
  out << "P6\n" << width << ' ' << height << "\n255\n";
  for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
    const std::uint8_t* p = presented.data() + i * 4;
    const char rgb[3] = {static_cast<char>(p[bgra ? 2 : 0]), static_cast<char>(p[1]),
        static_cast<char>(p[bgra ? 0 : 2])};
    out.write(rgb, 3);
  }
  if (!out) throw std::runtime_error("cannot write " + path);
}

} // namespace toon_kumihimo
