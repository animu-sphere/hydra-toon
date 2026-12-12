// SPDX-License-Identifier: Apache-2.0
// The dedicated Kumihimo host's inspector, resizable scene pane and toolbar.
#pragma once

#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/input/scrollbar.hpp>
#include <kumihimo/input/split_pane.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/text/text.hpp>
#include <kumihimo/ui/document.hpp>
#include <kumihimo/ui/tree.hpp>
#include <kumihimo/ui/authoring.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace toon_kumihimo {

// What the panel shows; the host fills it each frame.
struct PanelState {
  bool handoff = true;
  std::uint64_t frame = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t samples = 1;
  std::uint64_t generation = 0;
  double frame_ms = 0;
  double render_ms = 0;
  double gpu_ms = 0;
  std::uint64_t readback_bytes = 0;
};

enum class PanelAction { SwitchPath,
  ResetCamera,
  ZoomIn,
  ZoomOut };

class Panel {
public:
  Panel();

  void Update(const PanelState& state, kumihimo::Size viewport);
  [[nodiscard]] std::vector<PanelAction> Dispatch(const kumihimo::InputEvent& event);

  [[nodiscard]] const kumihimo::UiDrawList& paint() const { return paint_; }
  [[nodiscard]] kumihimo::Rect bounds(const char* id) const;
  [[nodiscard]] kumihimo::Rect viewport() const {
    return bounds("viewport");
  }
  [[nodiscard]] bool IsScenePoint(kumihimo::Point position) const;
  [[nodiscard]] bool resizing() const {
    return splitter_.dragging();
  }
  // The Inspector scrollbar's thumb holds the primary pointer.
  [[nodiscard]] bool scrolling() const {
    return scrollbar_.dragging();
  }
  // The Inspector's accepted, layout-clamped scroll offset.
  [[nodiscard]] float inspector_scroll() const {
    return scroll_.y;
  }
  [[nodiscard]] bool HitsSplitter(kumihimo::Point position) const;
  [[nodiscard]] float sidebar_size() const {
    return sidebar_size_;
  }

private:
  [[nodiscard]] kumihimo::HitTestInput hit() const;
  void Paint();
  void RevealFocus();
  [[nodiscard]] bool ThumbHovered() const;
  [[nodiscard]] bool ThumbFocused() const;

  kumihimo::authoring::Session session_;
  kumihimo::ValidationContext actions_;
  kumihimo::StyleSheet sheet_;
  std::unique_ptr<kumihimo::TextShaper> text_;
  std::unique_ptr<kumihimo::UiTree> tree_;
  std::vector<kumihimo::StyleDeclarations> overrides_;
  std::vector<kumihimo::ResolvedStyle> styles_;
  kumihimo::LayoutResult layout_;
  kumihimo::UiDrawList paint_;
  // Press owners carry over immutable replacements by author ID, so
  // telemetry keeps updating while a button is held.
  kumihimo::PointerDispatcher pointer_{kumihimo::PointerSnapshotPolicy::compatible_author_ids};
  kumihimo::FocusDispatcher focus_;
  kumihimo::SplitPaneDispatcher splitter_{"workspace"};
  kumihimo::ScrollbarDispatcher scrollbar_{"inspector-scrollbar", "inspector"};
  // The Inspector ScrollView's last accepted padding-box height and scroll
  // geometry, which the scrollbar observes; height zero before the first.
  kumihimo::authoring::ScrollBox inspector_box_{};
  kumihimo::InteractionState interaction_;
  std::optional<kumihimo::PointerMove> pointer_position_;
  std::chrono::microseconds pointer_time_{0};
  kumihimo::Point scroll_;
  float sidebar_size_ = 280;
  bool pointer_down_ = false;
  PanelState state_;
  kumihimo::Size size_{};
};

} // namespace toon_kumihimo
