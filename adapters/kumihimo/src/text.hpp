// SPDX-License-Identifier: Apache-2.0
// The Kumihimo host's text. FontId 0 keeps Kumihimo's placeholder glyphs,
// which its Vulkan renderer draws itself, for the workspace's titles and
// controls. The fonts compiled into Kumihimo, Inter ("ui") and JetBrains Mono
// ("mono"), are shaped by its builtin stb_truetype shaper and drawn from a
// frame-local glyph atlas, for measurements and their names. Views name the
// three faces "placeholder", "ui" and "mono".
#pragma once

#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/text/text.hpp>

#include <string>
#include <utility>
#include <vector>

namespace toon_kumihimo {

inline constexpr kumihimo::FontId kPlaceholderFont{0};
inline constexpr kumihimo::FontId kUiFont{1};
inline constexpr kumihimo::FontId kMonoFont{2};

class Text final : public kumihimo::TextShaper {
public:
  Text();
  Text(const Text&) = delete;
  Text& operator=(const Text&) = delete;

  // The names views select the faces by, with their FontIds.
  [[nodiscard]] static std::vector<std::pair<std::string, kumihimo::FontId>> fonts();

  kumihimo::Result<kumihimo::TextMetrics> measure(std::string_view utf8,
      const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints = {}) override;
  kumihimo::Result<kumihimo::GlyphRun> shape(std::string_view utf8,
      const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints = {}) override;
  // The compiled-in faces' revision: the placeholder face never changes, so
  // layout and paint reuse a text's measurement and runs until a face does.
  [[nodiscard]] std::optional<std::uint64_t> shaping_revision() const override;

  // Replaces the runs of the compiled-in faces with images of atlas pages
  // whose handles start at `first`; placeholder runs pass through in place.
  [[nodiscard]] kumihimo::Result<kumihimo::GlyphAtlasFrame> Prepare(
      const kumihimo::UiDrawList& list, float scale, kumihimo::ImageHandle first,
      kumihimo::GlyphAtlasLimits limits = {});

private:
  kumihimo::PlaceholderTextShaper placeholder_;
  kumihimo::BuiltinFontShaper shaper_;
  kumihimo::GlyphCache cache_{shaper_};
};

} // namespace toon_kumihimo
