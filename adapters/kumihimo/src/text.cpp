// SPDX-License-Identifier: Apache-2.0
#include "text.hpp"

#include <type_traits>
#include <utility>
#include <variant>

#if TOON_KUMIHIMO_FONTS
#include <kumihimo/fonts/font_shaper.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#endif

namespace toon_kumihimo {

#if TOON_KUMIHIMO_FONTS
struct Text::Fonts {
  kumihimo::FontShaper shaper;
  kumihimo::GlyphCache cache{shaper};
};
#else
struct Text::Fonts {};
#endif

Text::Text(std::vector<std::byte> font) {
#if TOON_KUMIHIMO_FONTS
  if (!font.empty()) {
    auto fonts = std::make_unique<Fonts>();
    if (fonts->shaper.set_face(kLabelFont, std::move(font)).empty())
      fonts_ = std::move(fonts);
  }
#else
  (void)font;
#endif
}

Text::~Text() = default;

kumihimo::FontId Text::label_font() const {
  return fonts_ ? kLabelFont : kPlaceholderFont;
}

kumihimo::Result<kumihimo::TextMetrics> Text::measure(std::string_view utf8,
    const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints) {
#if TOON_KUMIHIMO_FONTS
  if (fonts_ && style.font == kLabelFont)
    return fonts_->shaper.measure(utf8, style, constraints);
#endif
  return placeholder_.measure(utf8, style, constraints);
}

kumihimo::Result<kumihimo::GlyphRun> Text::shape(std::string_view utf8,
    const kumihimo::TextStyle& style, const kumihimo::TextConstraints& constraints) {
#if TOON_KUMIHIMO_FONTS
  if (fonts_ && style.font == kLabelFont)
    return fonts_->shaper.shape(utf8, style, constraints);
#endif
  return placeholder_.shape(utf8, style, constraints);
}

kumihimo::Result<kumihimo::GlyphAtlasFrame> Text::Prepare(const kumihimo::UiDrawList& list,
    float scale, kumihimo::ImageHandle first, kumihimo::GlyphAtlasLimits limits) {
#if TOON_KUMIHIMO_FONTS
  if (fonts_) {
    // prepare_glyph_atlas lowers every glyph run, so each placeholder run
    // stands in as an image of a handle far from any page or binding, and
    // returns in its place afterwards.
    constexpr std::uint64_t kStandIn = 0xFFFF'0000'0000'0000ULL;
    std::vector<kumihimo::DrawGlyphRun> placeholders;
    kumihimo::UiDrawList source;
    source.commands.reserve(list.commands.size());
    for (const auto& command : list.commands) {
      const auto* run = std::get_if<kumihimo::DrawGlyphRun>(&command);
      if (run && run->run.font == kPlaceholderFont) {
        source.commands.push_back(kumihimo::DrawImage{
            {{0, 0}, {1, 1}}, {kStandIn + placeholders.size()}});
        placeholders.push_back(*run);
      } else {
        source.commands.push_back(command);
      }
    }
    auto frame = kumihimo::prepare_glyph_atlas(source, fonts_->cache, scale, first, limits);
    if (!frame) return frame;
    for (auto& command : frame.value->draw_list.commands) {
      const auto* image = std::get_if<kumihimo::DrawImage>(&command);
      if (image && image->image.value >= kStandIn &&
          image->image.value - kStandIn < placeholders.size())
        command = placeholders[image->image.value - kStandIn];
    }
    return frame;
  }
#else
  (void)scale;
  (void)first;
  (void)limits;
#endif
  kumihimo::GlyphAtlasFrame frame;
  frame.draw_list = list;
  return {std::move(frame), {}};
}

} // namespace toon_kumihimo
