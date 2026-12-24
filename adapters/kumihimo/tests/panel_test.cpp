// SPDX-License-Identifier: Apache-2.0
#include "compare.hpp"
#include "panel.hpp"

#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <variant>

namespace {

void Require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

kumihimo::Point Center(kumihimo::Rect rect) {
  return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
}

void PanelContract() {
  using namespace kumihimo;
  using toon_kumihimo::PanelAction;
  toon_kumihimo::Panel panel;
  toon_kumihimo::PanelState state;
  Size size{1024, 640};
  std::int64_t time = 0;
  const auto event = [&](auto data) {
    return panel.Dispatch({std::chrono::microseconds(++time), std::move(data)});
  };
  // Tab order runs through every Inspector control; walk it to a target.
  const auto focus = [&](const char* id, auto direction) {
    for (int step = 0; step < 64 && panel.focused() != id; ++step)
      (void)event(direction);
    Require(panel.focused() == id, "focus navigation must reach every control");
  };
  const auto click = [&](const char* id, PanelAction action) {
    const Point position = Center(panel.bounds(id));
    Require(event(PointerDown{{1}, position}).empty(), "press must not activate");
    const auto pressed = panel.paint();
    // Telemetry changes every frame while native clicks span several frames.
    for (int i = 0; i < 3; ++i) {
      ++state.frame;
      panel.Update(state, size);
    }
    Require(panel.paint() != pressed, "telemetry must keep updating during a press");
    const auto actions = event(PointerUp{{1}, position});
    Require(actions == std::vector{action}, "click across frames lost or duplicated its action");
  };
  panel.Update(state, size);
  Require(panel.viewport().size.width > 600 && panel.viewport().size.height == size.height,
      "scene must fill the remaining split pane");
  Require(!panel.paint().commands.empty(), "workspace must paint");
  Require(panel.IsScenePoint({800, 400}), "scene input must reach the camera");
  Require(!panel.IsScenePoint(Center(panel.bounds("switch"))),
      "inspector input must not reach the camera");
  Require(!panel.IsScenePoint(Center(panel.bounds("reset"))),
      "toolbar input must not reach the camera");
  (void)event(PointerMove{{1}, Center(panel.bounds("switch"))});
  const auto hovered = panel.paint();
  panel.Update(state, size);
  Require(panel.paint() == hovered, "stationary hover must survive telemetry snapshots");
  Require(event(PointerUp{{1}, Center(panel.bounds("switch"))}).empty(),
      "release without press must not activate");
  click("switch", PanelAction::SwitchPath);
  click("reset", PanelAction::ResetCamera);
  click("zoom-in", PanelAction::ZoomIn);
  click("zoom-out", PanelAction::ZoomOut);

  auto point = Center(panel.bounds("switch"));
  (void)event(PointerDown{{1}, point});
  Require(event(PointerUp{{1}, {800, 400}}).empty(), "drag-out must cancel activation");
  (void)event(PointerDown{{1}, point});
  (void)event(PointerCancel{{1}});
  Require(event(PointerUp{{1}, point}).empty(), "capture loss must cancel activation");

  const float before = panel.sidebar_size();
  point = Center(panel.bounds("workspace-handle"));
  Require(panel.HitsSplitter(point), "separator must have a resize hit region");
  (void)event(PointerDown{{1}, point});
  Require(panel.resizing(), "separator must capture a primary press");
  (void)event(PointerMove{{1}, {point.x + 48, point.y}});
  Require(std::abs(panel.sidebar_size() - before - 48) < 0.01F,
      "separator must resize the inspector in logical units");
  panel.Update(state, size);
  (void)event(PointerMove{{1}, {point.x + 64, point.y}});
  Require(std::abs(panel.sidebar_size() - before - 64) < 0.01F,
      "separator capture must survive a new snapshot");
  (void)event(PointerUp{{1}, {point.x + 64, point.y}});
  Require(!panel.resizing(), "separator must release capture");

  const float dragged = panel.sidebar_size();
  (void)event(Navigate{Direction::left});
  Require(panel.sidebar_size() == dragged - 8, "focused separator must support arrow keys");
  (void)event(KeyDown{Key::home});
  Require(panel.sidebar_size() == 176, "Home must reach the inspector minimum");
  focus("switch", FocusPrevious{});
  Require(event(Activate{}) == std::vector{PanelAction::SwitchPath},
      "keyboard and pointer must request the same path command");
  focus("reset", FocusNext{});
  Require(event(Activate{}) == std::vector{PanelAction::ResetCamera},
      "Tab must reach the viewport toolbar");

  // Animation: the transport's buttons request their actions, the time code
  // Slider requests a seek to its stop, and the host's own time updates
  // request nothing.
  state.animated = true;
  state.start = 1;
  state.end = 3;
  state.time = 1;
  panel.Update(state, size);
  focus("animation-step-forward", FocusNext{});
  Require(event(Activate{}) == std::vector{PanelAction::StepForward},
      "Step +1 must request a step");
  focus("animation-time", FocusNext{});
  Require(event(Navigate{Direction::right}) == std::vector{PanelAction::Seek} &&
              panel.seek_time() == 2,
      "the time code Slider must request a seek to its next stop");
  state.time = 2.5;
  panel.Update(state, size);
  Require(panel.seek_time() == 3, "the Slider must show the nearest whole time code");
  state.playing = true;
  state.time = 2.75;
  panel.Update(state, size);
  Require(event(PointerMove{{1}, {800, 400}}).empty(),
      "the host's own time updates must not request a seek");
  state.animated = false;
  panel.Update(state, size);

  for (const float scale : {1.0F, 1.25F, 1.5F, 2.0F}) {
    size = {640 / scale, 360 / scale};
    panel.Update(state, size);
    const auto viewport = panel.viewport();
    Require(viewport.origin.x >= 0 && viewport.origin.x + viewport.size.width <= size.width + 0.01F &&
                viewport.size.width > 0 && viewport.size.height == size.height,
        "scaled layout must retain a nonempty scene inside the window");
    const auto previous = panel.bounds("help").origin.y;
    (void)event(Scroll{{20, 100}, {0, 1000}});
    Require(panel.bounds("help").origin.y < previous,
        "wheel over inspector must scroll its clipped contents");
    (void)event(Scroll{{20, 100}, {0, -1000}});
    Require(panel.inspector_scroll() == 0, "wheel must return the inspector to its top");
    const auto top = panel.bounds("help").origin.y;

    const auto thumb = Center(panel.bounds("inspector-scrollbar-thumb"));
    Require(!panel.IsScenePoint(thumb), "scrollbar input must not reach the camera");
    (void)event(PointerDown{{1}, thumb});
    Require(panel.scrolling(), "scrollbar thumb must capture a primary press");
    (void)event(PointerMove{{1}, {thumb.x, thumb.y + 12}});
    ++state.frame;
    panel.Update(state, size);
    Require(panel.scrolling(), "scrollbar capture must survive a new snapshot");
    (void)event(PointerMove{{1}, {thumb.x, thumb.y + 24}});
    Require(event(PointerUp{{1}, {thumb.x, thumb.y + 24}}).empty(),
        "scrollbar drag must not request a host action");
    const float dragged_scroll = panel.inspector_scroll();
    Require(!panel.scrolling() && dragged_scroll > 0,
        "scrollbar drag must scroll the inspector and release");
    Require(panel.bounds("help").origin.y < top,
        "scrollbar drag must move the inspector's clipped contents");
    (void)event(Scroll{{20, 100}, {0, 20}});
    Require(panel.inspector_scroll() > dragged_scroll,
        "wheel and scrollbar must share one inspector offset");
    (void)event(Scroll{{20, 100}, {0, -1000}});

    // The press focused the thumb, which steps by keys; then back to the
    // Inspector's Switch, and forward past its controls and the divider to
    // the toolbar.
    (void)event(Navigate{Direction::down});
    Require(panel.inspector_scroll() == 16, "focused scrollbar must step the inspector");
    (void)event(KeyDown{Key::end});
    const float maximum = panel.inspector_scroll();
    Require(maximum > 16, "End must reach the inspector's scroll limit");
    (void)event(Navigate{Direction::down});
    Require(panel.inspector_scroll() == maximum, "scrolling must clamp at the limit");
    focus("switch", FocusPrevious{});
    Require(event(Activate{}) == std::vector{PanelAction::SwitchPath},
        "focus navigation must reveal the scrolled inspector control");
    Require(panel.bounds("switch").origin.y >= 0, "focus reveal must show the Switch");
    focus("reset", FocusNext{});
  }
  size = {1024, 640};
  panel.Update(state, size);
  Require(panel.sidebar_size() <= 176, "growing must not restore an obsolete sidebar request");

  point = Center(panel.bounds("switch"));
  (void)event(PointerDown{{1}, point});
  size = {800, 500};
  panel.Update(state, size);
  Require(event(PointerUp{{1}, point}).empty(), "resize must cancel an old button press");
  size = {120, 80};
  panel.Update(state, size);
  Require(panel.viewport().size.width > 0, "tiny windows must retain a scene region");
}

void CompositeContract() {
  using namespace toon_kumihimo;
  Toon::ColorProduct product;
  product.width = 2;
  product.height = 2;
  product.row_pitch = 12;
  product.payload.resize(24, 0);
  std::vector<std::uint8_t> presented(6 * 4 * 4, 255);
  const PixelRect region{3, 1, 5, 3};
  for (std::uint32_t y = 1; y < 3; ++y) {
    for (std::uint32_t x = 3; x < 5; ++x) {
      for (std::uint32_t c = 0; c < 3; ++c)
        presented[(y * 6 + x) * 4 + c] = 0;
    }
  }
  for (const bool bgra : {false, true}) {
    auto result = CompareComposite(presented, 6, 4, bgra, product, {}, region, {});
    Require(result.pixels == 4 && result.exact == 4 && result.max_difference == 0,
        "comparison must map a padded product into its offset scene region");
    presented[(1 * 6 + 3) * 4] = 255;
    result = CompareComposite(presented, 6, 4, bgra, product, {}, region, {3, 1, 4, 2});
    Require(result.pixels == 3 && result.exact == 3,
        "comparison must exclude only toolbar pixels inside the scene");
    presented[(1 * 6 + 3) * 4] = 0;
  }
  bool rejected = false;
  try {
    (void)CompareComposite(presented, 6, 4, false, product, {}, {5, 1, 7, 3}, {});
  } catch (const std::runtime_error&) {
    rejected = true;
  }
  Require(rejected, "comparison must reject a region outside the swapchain");
}

} // namespace

int main() {
  try {
    PanelContract();
    CompositeContract();
    std::cout << "Kumihimo workspace layout, input and composite contracts passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
