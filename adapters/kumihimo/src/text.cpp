// SPDX-License-Identifier: Apache-2.0
#include "text.hpp"

#include <kumihimo/default_fonts/font_roles.hpp>

#include <stdexcept>

namespace toon_kumihimo {

Text::Text() {
  // The embedded faces take FontIds from 16 up, clear of the aliases.
  const auto registered = kumihimo::default_fonts::register_default_fonts(
      shaper_, {.first_face = kumihimo::FontId{16}, .ui = kUiFont, .mono = kMonoFont});
  if (!registered) throw std::runtime_error("Kumihimo's compiled-in fonts were rejected");
}

std::vector<std::pair<std::string, kumihimo::FontId>> Text::fonts() {
  return {{"placeholder", kPlaceholderFont}, {"ui", kUiFont}, {"mono", kMonoFont}};
}

kumihimo::Result<kumihimo::TextMetrics> Text::measure(std::string_view utf8,
    const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints) {
  if (style.font == kPlaceholderFont) return placeholder_.measure(utf8, style, constraints);
  return shaper_.measure(utf8, style, constraints);
}

std::optional<std::uint64_t> Text::shaping_revision() const {
  return shaper_.shaping_revision();
}

kumihimo::Result<kumihimo::GlyphRun> Text::shape(std::string_view utf8,
    const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints) {
  if (style.font == kPlaceholderFont) return placeholder_.shape(utf8, style, constraints);
  return shaper_.shape(utf8, style, constraints);
}

kumihimo::Result<kumihimo::GlyphAtlasFrame> Text::Prepare(const kumihimo::UiDrawList& list,
    float scale, kumihimo::ImageHandle first, kumihimo::GlyphAtlasLimits limits) {
  limits.pass_through_fonts = {kPlaceholderFont};
  return kumihimo::prepare_glyph_atlas(list, cache_, scale, first, limits);
}

} // namespace toon_kumihimo
