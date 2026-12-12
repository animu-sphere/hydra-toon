// SPDX-License-Identifier: Apache-2.0
// The Kumihimo host's text: FontId 0 keeps Kumihimo's placeholder glyphs,
// which its Vulkan renderer draws itself, and FontId 1 is a real face shaped
// by Kumihimo's fonts module and drawn from a frame-local glyph atlas.
#pragma once

#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/text/text.hpp>

#include <cstddef>
#include <memory>
#include <vector>

namespace toon_kumihimo {

inline constexpr kumihimo::FontId kPlaceholderFont{0};
inline constexpr kumihimo::FontId kLabelFont{1};

class Text final : public kumihimo::TextShaper {
public:
  // Without font bytes, or built without TOON_KUMIHIMO_FONTS, every run is a
  // placeholder run and label_font() is the placeholder font.
  explicit Text(std::vector<std::byte> font = {});
  ~Text() override;
  Text(const Text&) = delete;
  Text& operator=(const Text&) = delete;

  [[nodiscard]] kumihimo::FontId label_font() const;

  kumihimo::Result<kumihimo::TextMetrics> measure(std::string_view utf8,
      const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints = {}) override;
  kumihimo::Result<kumihimo::GlyphRun> shape(std::string_view utf8,
      const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints = {}) override;

  // Replaces the real-font runs of `list` with images of atlas pages whose
  // handles start at `first`, leaving placeholder runs and every other
  // command where they are. Without a real font the list is returned as is.
  [[nodiscard]] kumihimo::Result<kumihimo::GlyphAtlasFrame> Prepare(
      const kumihimo::UiDrawList& list, float scale, kumihimo::ImageHandle first,
      kumihimo::GlyphAtlasLimits limits = {});

private:
  struct Fonts;
  kumihimo::PlaceholderTextShaper placeholder_;
  std::unique_ptr<Fonts> fonts_;
};

} // namespace toon_kumihimo
