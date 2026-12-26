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
  // Slider shows the exact time and requests seeks to its stops, and the
  // host's own time updates request nothing.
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
  Require(panel.seek_time() == 2.5F, "the continuous Slider must show the exact time");
  Require(event(Navigate{Direction::left}) == std::vector{PanelAction::Seek} &&
              panel.seek_time() == 2,
      "a step from between codes must seek to a whole time code");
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
    (void)event(Scroll{{20, 100}, {0, -100000}});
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
  Toon::CompositeBackground black;
  black.color = {0, 0, 0};
  for (std::uint32_t y = 1; y < 3; ++y) {
    for (std::uint32_t x = 3; x < 5; ++x) {
      for (std::uint32_t c = 0; c < 3; ++c)
        presented[(y * 6 + x) * 4 + c] = 0;
    }
  }
  for (const bool bgra : {false, true}) {
    auto result = CompareComposite(presented, 6, 4, bgra, product, black, region, {});
    Require(result.pixels == 4 && result.exact == 4 && result.max_difference == 0,
        "comparison must map a padded product into its offset scene region");
    presented[(1 * 6 + 3) * 4] = 255;
    result = CompareComposite(presented, 6, 4, bgra, product, black, region, {3, 1, 4, 2});
    Require(result.pixels == 3 && result.exact == 3,
        "comparison must exclude only toolbar pixels inside the scene");
    presented[(1 * 6 + 3) * 4] = 0;
  }
  bool rejected = false;
  try {
    (void)CompareComposite(presented, 6, 4, false, product, black, {5, 1, 7, 3}, {});
  } catch (const std::runtime_error&) {
    rejected = true;
  }
  Require(rejected, "comparison must reject a region outside the swapchain");
  // A checkerboard starts at the scene's corner, wherever the scene is, and
  // a saved capture is what the comparison expects of the window.
  Toon::CompositeBackground checker;
  checker.checkerboard = true;
  checker.checker_size = 1;
  checker.color = {0, 0, 0};
  checker.alternate = {1, 1, 1};
  product.payload[3] = 255;  // An opaque black texel covers its cell.
  product.payload[4] = product.payload[5] = product.payload[6] = product.payload[7] = 0;
  const auto image = Composite(product, checker);
  Require(image.size() == 16 && image[0] == 0 && image[4] == 255 && image[8] == 255 && image[12] == 0 &&
              image[3] == 255,
      "the capture must composite the product over the checkerboard");
  for (std::uint32_t y = 0; y < 2; ++y) {
    for (std::uint32_t x = 0; x < 2; ++x) {
      for (std::uint32_t c = 0; c < 4; ++c)
        presented[((y + 1) * 6 + x + 3) * 4 + c] = image[(y * 2 + x) * 4 + c];
    }
  }
  const auto matched = CompareComposite(presented, 6, 4, false, product, checker, region, {});
  Require(matched.pixels == 4 && matched.exact == 4, "comparison must follow the checkerboard's cells");
}

// Background, the MSAA keys and the hidden UI.
void VisibilityContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  const Size size{1024, 600};
  std::int64_t time = 0;
  const auto event = [&](auto data) {
    return panel.Dispatch({std::chrono::microseconds(++time), std::move(data)});
  };
  const auto missing = [&](const char* id) {
    try {
      (void)panel.bounds(id);
      return false;
    } catch (const std::runtime_error&) {
      return true;
    }
  };
  panel.Update(state, size);
  Require(!panel.settings().background.checkerboard && missing("checker-size"), "the background starts as one colour");
  for (int step = 0; step < 200 && panel.focused() != "checkerboard"; ++step) (void)event(FocusNext{});
  (void)event(Activate{});
  panel.Update(state, size);
  Require(panel.settings().background.checkerboard && panel.settings().background.checker_size == 16 &&
              !missing("alternate") && !missing("checker-size"),
      "the checkerboard shows its alternate colour and cell size");
  for (int step = 0; step < 9 && panel.focused() != "checker-size"; ++step) (void)event(FocusNext{});
  (void)event(KeyDown{Key::home});
  Require(panel.settings().background.checker_size == 1, "Home must reach one pixel a cell");
  panel.SetSamples(8);
  Require(panel.settings().samples == 8, "the host's keys must choose the MSAA count");

  (void)event(Scroll{{100, 300}, {0, 200}});
  const float offset = panel.inspector_scroll(), sidebar = panel.sidebar_size();
  Require(offset > 0, "the inspector must scroll");
  (void)event(PointerDown{{1}, Center(panel.bounds("workspace-handle"))});
  Require(panel.resizing(), "the divider must take the press");
  panel.SetHidden(true);
  panel.Update(state, size);
  const auto scene = panel.bounds("scene");
  Require(panel.hidden() && missing("inspector") && missing("toolbar") && !panel.resizing() &&
              scene.origin.x == 0 && scene.size.width == size.width && scene.size.height == size.height,
      "hiding the UI must give the scene the window");
  Require(!panel.HitsSplitter({sidebar, 300}) && panel.IsScenePoint({20, 300}) && panel.SceneRequest(1.0F),
      "the scene must take the hidden UI's place");
  panel.SetHidden(false);
  panel.Update(state, size);
  Require(!missing("toolbar") && panel.inspector_scroll() == offset && panel.sidebar_size() == sidebar &&
              panel.settings().samples == 8,
      "the UI must come back as it was");
}

// Typing: a focused number field reports editing, so the host routes
// characters and editing keys to it, and Enter commits the typed value.
void EditingContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  const Size size{1024, 1600};
  std::int64_t time = 0;
  const auto event = [&](auto data) {
    return panel.Dispatch({std::chrono::microseconds(++time), std::move(data)});
  };
  panel.Update(state, size);
  Require(!panel.editing(), "nothing edits before a text field has focus");
  for (int step = 0; step < 96 && panel.focused() != "key-direction-x"; ++step)
    (void)event(FocusNext{});
  Require(panel.focused() == "key-direction-x" && panel.editing(),
      "a focused key direction component must take typing");
  (void)event(KeyDown{Key::end});
  for (int i = 0; i < 8; ++i) (void)event(KeyDown{Key::backspace});
  (void)event(TextInput{"-0.5"});
  (void)event(KeyDown{Key::enter});
  Require(std::abs(panel.settings().lighting.key_direction.x + 0.5F) < 1e-6F,
      "Enter must commit the typed key direction");
  (void)event(FocusNext{});
  Require(panel.focused() == "key-direction-y" && panel.editing(), "Tab must reach the next component");
}

// Morphs and Materials over evaluated values: choosing a mesh or an MToon
// material shows its values, and the Slider or a committed field asks the
// host for an override, which Release takes back.
void SceneContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  Toon::FrameSnapshot scene;
  Toon::MeshSnapshot mesh;
  mesh.id = 7;
  mesh.morph_offsets = std::make_shared<std::vector<Toon::ToonMorphOffset>>(1);
  mesh.morph_weights = std::make_shared<std::vector<float>>(std::vector<float>{0.25F, 0.5F});
  mesh.material = 3;
  scene.meshes.push_back(mesh);
  Toon::MaterialSnapshot material;
  material.id = 3;
  material.material.model = Toon::ToonShadingModel::MToon;
  material.material.alpha = 0.75F;
  scene.materials.push_back(material);
  state.scene_values = &scene;
  const Size size{1024, 4000};
  std::int64_t time = 0;
  const auto event = [&](auto data) {
    return panel.Dispatch({std::chrono::microseconds(++time), std::move(data)});
  };
  const auto focus = [&](const char* id) {
    for (int step = 0; step < 256 && panel.focused() != id; ++step)
      (void)event(FocusNext{});
    Require(panel.focused() == id, "focus navigation must reach every scene control");
  };
  panel.Update(state, size);
  focus("morph-meshes-item-7");
  (void)event(Activate{});
  panel.Update(state, size);
  focus("morph-weight");
  (void)event(Navigate{Direction::right});
  auto edits = panel.TakeEdits();
  Require(edits.morphs.size() == 1 && edits.morphs[0].mesh == 7 && edits.morphs[0].weights &&
              (*edits.morphs[0].weights)[0] > 0.25F && (*edits.morphs[0].weights)[1] == 0.5F,
      "the weight Slider must override the chosen weight alone");
  for (const float beyond : {1.5F, -0.25F}) {
    scene.meshes[0].morph_weights = std::make_shared<std::vector<float>>(std::vector<float>{beyond, 0.5F});
    panel.Update(state, size);
    Require(panel.TakeEdits().empty(), "a weight beyond 0 to 1 must show without an edit");
  }
  scene.meshes[0].morph_weights = std::make_shared<std::vector<float>>(*edits.morphs[0].weights);
  scene.meshes[0].morph_weights_overridden = true;
  panel.Update(state, size);
  // A row of the weights moves the Slider to that weight without an edit.
  focus("morph-weights-item-1");
  (void)event(Activate{});
  Require(panel.TakeEdits().empty(), "choosing a weight must not edit it");
  panel.Update(state, size);
  focus("morph-weight");
  (void)event(Navigate{Direction::right});
  edits = panel.TakeEdits();
  Require(edits.morphs.size() == 1 && edits.morphs[0].weights && (*edits.morphs[0].weights)[1] > 0.5F &&
              (*edits.morphs[0].weights)[0] == (*scene.meshes[0].morph_weights)[0],
      "the weight Slider must override the weight of the chosen row");
  panel.Update(state, size);
  focus("morph-release");
  (void)event(Activate{});
  edits = panel.TakeEdits();
  Require(edits.morphs.size() == 1 && !edits.morphs[0].weights, "Release must follow the scene again");

  focus("materials-item-3");
  (void)event(Activate{});
  panel.Update(state, size);
  focus("m-alpha/field");
  Require(panel.editing(), "a material value must take typing");
  (void)event(KeyDown{Key::end});
  for (int i = 0; i < 8; ++i) (void)event(KeyDown{Key::backspace});
  (void)event(TextInput{"0.4"});
  (void)event(KeyDown{Key::enter});
  edits = panel.TakeEdits();
  Require(edits.materials.size() == 1 && edits.materials[0].material == 3 && edits.materials[0].values &&
              std::abs(edits.materials[0].values->alpha - 0.4F) < 1e-6F &&
              edits.materials[0].values->model == Toon::ToonShadingModel::MToon,
      "a committed MToon value must override the material");
  // The scene publishes the override; the draft keeps what was typed and no
  // second override is asked for.
  scene.materials[0].material = *edits.materials[0].values;
  scene.materials[0].parameters_overridden = true;
  panel.Update(state, size);
  Require(panel.TakeEdits().empty(), "a published override must not be asked for again");
  focus("material-release-all");
  (void)event(Activate{});
  edits = panel.TakeEdits();
  Require(edits.materials.size() == 1 && !edits.materials[0].values,
      "Release all must release the material override");

  // Textures: the chosen row's transform is edited, and no other's.
  scene.materials[0].parameters_overridden = false;
  scene.materials[0].material.base_texture.texture = 5;
  scene.materials[0].material.base_texture.offset = {0.1F, 0.2F};
  scene.materials[0].material.mtoon.shade_texture.texture = 6;
  scene.materials[0].material.mtoon.shade_texture.offset = {0.1F, 0.7F};
  panel.Update(state, size);
  const auto type = [&](const char* id, const char* text) {
    focus(id);
    (void)event(KeyDown{Key::end});
    for (int i = 0; i < 8; ++i) (void)event(KeyDown{Key::backspace});
    (void)event(TextInput{text});
    (void)event(KeyDown{Key::enter});
  };
  focus("material-textures-item-shade");
  (void)event(Activate{});
  Require(panel.TakeEdits().empty(), "choosing a texture must not edit it");
  panel.Update(state, size);
  type("t-offset/field-u", "0.3");
  type("t-rotation/field", "1.5");
  edits = panel.TakeEdits();
  Require(edits.materials.size() == 2 && edits.materials[1].values, "each committed transform value must override");
  auto expected = scene.materials[0].material;
  expected.mtoon.shade_texture.offset = {0.3F, 0.7F};
  expected.mtoon.shade_texture.rotation = 1.5F;
  Require(*edits.materials[1].values == expected, "a transform edit must change the chosen texture's transform alone");
  // Choosing another row then edits that texture's own transform.
  scene.materials[0].material = expected;
  panel.Update(state, size);
  type("t-scale/field-v", "2");
  focus("material-textures-item-base");
  (void)event(Activate{});
  (void)panel.TakeEdits();
  expected.mtoon.shade_texture.scale.y = 2;
  scene.materials[0].material = expected;
  panel.Update(state, size);
  type("t-offset/field-v", "0.25");
  edits = panel.TakeEdits();
  expected.base_texture.offset.y = 0.25F;
  Require(edits.materials.size() == 1 && *edits.materials[0].values == expected,
      "the base texture's transform must be edited after its row is chosen");

  // MMD lists its textures and tints; the section edits none of them.
  scene.materials[0].material.model = Toon::ToonShadingModel::MMD;
  panel.Update(state, size);
  Require(panel.bounds("material-values-row-toon_tint_add").size.height > 0 &&
              panel.bounds("material-values-row-texture_base_offset").size.height > 0,
      "MMD must list its texture transforms and tints");
  // A material and mesh the scene no longer has are not chosen again when
  // another scene brings their ids back.
  const auto kept = scene;
  scene = {};
  panel.Update(state, size);
  scene = kept;
  panel.Update(state, size);
  bool shown = true;
  try {
    (void)panel.bounds("material-status");
  } catch (const std::runtime_error&) {
    shown = false;
  }
  Require(!shown, "a material that left the scene must leave the section");
}

} // namespace

// Skeleton: the section lists the skeletons it is given, the chosen one's
// joints and the highlighted joint, and the scene's overlay is painted over
// its image, placed in the scene pane and under the toolbar.
void SkeletonContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::closed);
  Require(!panel.wants_skeletons(), "closed, without bones shown, no skeletons are read");
  toon_kumihimo::Panel open(4, {}, toon_kumihimo::Sections::open);
  Require(open.wants_skeletons(), "an open Skeleton section reads the skeletons");
  toon_kumihimo::PanelState state;
  std::vector<Toon::viewport::SkeletonDebug> skeletons(1);
  skeletons[0].path = "/Rig/Skel";
  skeletons[0].joints = {{"root", -1, {0, 0, 0}}, {"spine", 0, {0, 1, 0}}, {"head", 1, {0, 2, 0}}};
  state.skeletons = &skeletons;
  const Size size{1024, 4000};
  std::int64_t time = 0;
  const auto event = [&](auto data) {
    return open.Dispatch({std::chrono::microseconds(++time), std::move(data)});
  };
  const auto focus = [&](const char* id) {
    for (int step = 0; step < 256 && open.focused() != id; ++step)
      (void)event(FocusNext{});
    Require(open.focused() == id, "focus navigation must reach every skeleton control");
  };
  open.Update(state, size);
  Require(open.skeleton_view().skeleton.empty(), "no joint is highlighted before a skeleton is chosen");
  focus("skeletons-item-/Rig/Skel");
  (void)event(Activate{});
  open.Update(state, size);
  auto view = open.skeleton_view();
  Require(view.joint.empty() && !view.show, "choosing a skeleton highlights no joint yet");
  const Point row = Center(open.bounds("joints-item-1"));
  (void)event(PointerDown{{1}, row});
  (void)event(PointerUp{{1}, row});
  open.Update(state, size);
  view = open.skeleton_view();
  Require(view.skeleton == "/Rig/Skel" && view.joint == "spine", "a press on a joint's row highlights it");
  (void)event(Navigate{Direction::down});
  (void)event(Activate{});
  open.Update(state, size);
  Require(open.skeleton_view().joint == "head", "arrows and Enter move the highlight");
  focus("show-skeleton");
  (void)event(Activate{});
  open.Update(state, size);
  Require(open.skeleton_view().show, "the checkbox draws the bones");
  // A long skeleton composes only the joints in view, and End reaches the last.
  for (int index = 3; index < 300; ++index)
    skeletons[0].joints.push_back({"joint" + std::to_string(index), index - 1, {0, 0, 0}});
  open.Update(state, size);
  bool composed = true;
  try {
    (void)open.bounds("joints-item-150");
  } catch (const std::runtime_error&) {
    composed = false;
  }
  Require(!composed && open.bounds("joints").size.height <= 240, "a long joint table must stay bounded");
  focus("joints-item-2");
  (void)event(KeyDown{Key::end});
  (void)event(Activate{});
  open.Update(state, size);
  Require(open.skeleton_view().joint == "joint299", "End must reach the last joint");
  const auto table = open.bounds("joints"), header = open.bounds("joints-header");
  const auto last = open.bounds("joints-item-299");
  Require(std::abs(header.origin.y - table.origin.y) < 1 && last.origin.y > header.origin.y + header.size.height &&
              last.origin.y + last.size.height <= table.origin.y + table.size.height + 1,
      "a scrolled joint table must keep its header over the rows");
  // The skeleton went away: the highlight goes with it.
  skeletons.clear();
  open.Update(state, size);
  Require(open.skeleton_view().skeleton.empty(), "a skeleton no longer in the stage is not highlighted");

  const auto request = open.SceneRequest(1.0F);
  Require(request.has_value(), "the scene pane must request a texture");
  // A dot at the image's centre, placed from its texel.
  ExternalTexture scene{"scene", ImageHandle{77}, request->extent, {{0, 0}, {1, 1}}, {}};
  const auto centre = external_texture_point(*request, scene,
      {static_cast<float>(request->extent.width) / 2, static_cast<float>(request->extent.height) / 2});
  Require(centre.has_value(), "a texel of the scene must have a place");
  DrawRect dot;
  dot.rect = {*centre, {4, 4}};
  dot.color = {1, 0, 1, 1};
  scene.overlay.commands = {dot};
  open.BindTextures({scene});
  open.Update(state, size);
  const auto frame = open.Prepare(1.0F, ImageHandle{1000});
  const auto& commands = frame.draw_list.commands;
  std::size_t image = commands.size(), over = commands.size(), toolbar = 0;
  for (std::size_t index = 0; index < commands.size(); ++index) {
    if (const auto* drawn = std::get_if<DrawImage>(&commands[index]); drawn && drawn->image == scene.image)
      image = index;
    if (const auto* drawn = std::get_if<DrawRect>(&commands[index])) {
      if (drawn->color == dot.color) over = index;
      if (drawn->rect == open.bounds("toolbar")) toolbar = index;
    }
  }
  Require(image < over && over < toolbar, "the overlay must paint over the scene image and under the toolbar");
}

// Shadow views: one labelled square per tile, each showing its quarter of the
// one image, asked for only while the section is on show.
void ShadowContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel closed(4, {}, toon_kumihimo::Sections::closed);
  Require(!closed.wants_shadow_previews(), "a closed section must ask for no previews");
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  state.handoff = true;
  state.shadow_views = 4;
  const Size size{1024, 4000};
  const auto missing = [&](const std::string& id) {
    try {
      (void)panel.bounds(id.c_str());
      return false;
    } catch (const std::runtime_error&) {
      return true;
    }
  };
  panel.Update(state, size);
  Require(panel.wants_shadow_previews() && missing("shadow-view-0") && missing("shadow-note"),
      "without previews there are no tiles");
  state.shadow_tiles = {{0, false, 1, 0}, {5, false, 1, 0}, {6, true, 1, 0.1}, {7, true, 1, 0.1}};
  panel.Update(state, size);
  std::vector<ExternalTexture> textures;
  for (std::size_t view = 0; view < 4; ++view) {
    const auto box = panel.bounds(toon_kumihimo::Panel::ShadowSlot(view).c_str());
    Require(box.size.width == 180 && box.size.height == 180, "a tile must be square");
    textures.push_back({toon_kumihimo::Panel::ShadowSlot(view), ImageHandle{90}, {512, 512},
        {{static_cast<float>(view % 2) / 2, static_cast<float>(view / 2) / 2}, {0.5F, 0.5F}}, {}});
  }
  panel.BindTextures(textures);
  std::size_t drawn = 0;
  for (const auto& command : panel.paint().commands) {
    const auto* image = std::get_if<DrawImage>(&command);
    if (!image || image->image != ImageHandle{90}) continue;
    Require(drawn < 4 && image->source == textures[drawn].source &&
                image->rect == panel.bounds(textures[drawn].name.c_str()),
        "a tile must show its own quarter in its own square");
    ++drawn;
  }
  Require(drawn == 4, "every tile must be painted");
  panel.SetHidden(true);
  Require(!panel.wants_shadow_previews(), "a hidden Inspector must ask for no previews");
  panel.SetHidden(false);
  // The readback path has no previews, and says so.
  state.handoff = false;
  state.shadow_tiles.clear();
  panel.Update(state, size);
  Require(missing("shadow-view-0") && !missing("shadow-note"), "the readback path must say it has no images");
}

// Timing: the tables follow the host's summaries only when their revision
// changes, and the GPU table needs timestamps.
void TimingContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  const Size size{1024, 4000};
  panel.Update(state, size);
  const float empty = panel.bounds("cpu-timing").size.height;
  const auto missing = [&](const char* id) {
    try {
      (void)panel.bounds(id);
      return false;
    } catch (const std::runtime_error&) {
      return true;
    }
  };
  Require(missing("gpu-timing"), "without timestamps there is no GPU table");
  Toon::viewport::Summary summary;
  summary.count = 3;
  summary.mean = 1.5;
  for (int i = 0; i < 6; ++i)
    state.cpu_timing.push_back({"row" + std::to_string(i), "row", summary});
  state.gpu_timing_rows.push_back({"frame", "frame", summary});
  state.gpu_timing = true;
  state.timing_revision = 1;
  panel.Update(state, size);
  const float filled = panel.bounds("cpu-timing").size.height;
  Require(filled > empty, "a new revision must list the CPU rows");
  Require(!missing("gpu-timing"), "with timestamps the GPU table is shown");
  state.cpu_timing.clear();
  panel.Update(state, size);
  Require(panel.bounds("cpu-timing").size.height == filled, "rows change only with the revision");
  state.timing_revision = 2;
  panel.Update(state, size);
  Require(panel.bounds("cpu-timing").size.height == empty, "the next revision replaces the rows");
}

// Measurements wait for the host's refresh or for input; what the host must
// say at once does not.
void RefreshContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  const Size size{1024, 4000};
  const auto same = [&] { return panel.paint().commands; };
  panel.Update(state, size);
  const auto shown = same();
  state.refresh = false;
  state.frame = 1234;
  state.meshes = 56;
  panel.Update(state, size);
  Require(same() == shown, "measurements must wait for a refresh");
  (void)panel.Dispatch({std::chrono::microseconds(1), PointerMove{{1}, {900, 300}}});
  panel.Update(state, size);
  Require(same() == shown, "a pointer passing over must not refresh measurements");
  (void)panel.Dispatch({std::chrono::microseconds(2), FocusNext{}});
  const auto focused = same();
  panel.Update(state, size);
  Require(same() != focused, "input must refresh measurements");
  const auto refreshed = same();
  state.open_error = "could not open";
  panel.Update(state, size);
  Require(same() != refreshed, "an error must not wait for a refresh");
}

// The live avatar's sections: absent without a session; with one, its
// transport asks the host, and the stage's transport gives way to it.
void AvatarContract() {
  using namespace kumihimo;
  toon_kumihimo::Panel panel(4, {}, toon_kumihimo::Sections::open);
  toon_kumihimo::PanelState state;
  const Size size{1024, 4000};
  std::int64_t time = 0;
  const auto event = [&](auto data) {
    return panel.Dispatch({std::chrono::microseconds(++time), std::move(data)});
  };
  const auto missing = [&](const char* id) {
    try {
      return panel.bounds(id).size.height <= 0;
    } catch (const std::exception&) {
      return true;
    }
  };
  const auto press = [&](const char* id) {
    for (int step = 0; step < 256 && panel.focused() != id; ++step)
      (void)event(FocusNext{});
    Require(panel.focused() == id, "focus navigation must reach every avatar control");
    return event(Activate{});
  };
  using Action = toon_kumihimo::PanelAction;
  const std::vector<Action> toggle{Action::ToggleAvatar}, reset{Action::ResetAvatar}, stop{Action::StopAvatar};
  state.animated = true;
  state.end = 24;
  panel.Update(state, size);
  Require(missing("avatar-play") && missing("avatar-runtime-status") && !missing("animation-play"),
      "a stage without a live avatar must show its own transport alone");

  Toon::viewport::AvatarRuntimeStatus avatar;
  avatar.avatar = "/Avatar";
  state.avatar = &avatar;
  panel.Update(state, size);
  Require(!missing("avatar-play") && !missing("avatar-status") && !missing("avatar-runtime-status") &&
              !missing("animation-live") && missing("animation-play") && missing("avatar-error"),
      "a live avatar must show its transport in place of the stage's");
  Require(press("avatar-play") == toggle && press("avatar-reset") == reset && press("avatar-stop") == stop,
      "the avatar's buttons must ask the host");
  const float quiet = panel.bounds("avatar-runtime-status").size.height;
  avatar.playing = true;
  avatar.error = "refused";
  avatar.look_at = "bone";
  // Two owners may report the same words.
  avatar.mismatches = {{"/Skin", "count"}, {"/Skin", "count"}};
  avatar.diagnostics = {{"spring:LIMIT", 2}};
  panel.Update(state, size);
  Require(!missing("avatar-error") && panel.bounds("avatar-runtime-status").size.height > quiet,
      "the avatar's error and its LookAt must be shown");
  // The VRM session ticks as physics does, and has nothing to admit.
  avatar.physics = avatar.vrm_session = true;
  panel.Update(state, size);
  Require(missing("avatar-admission"), "a VRM session must show no admission list");
  avatar.vrm_session = false;
  panel.Update(state, size);
  Require(!missing("avatar-admission"), "a physics session must show what was admitted");
  const float before = panel.bounds("avatar-physics-sections").size.height;
  avatar.damping_normalizations = {{"/Asset/Joint.damping", 2.0F, 1.0F}};
  avatar.inert_joints = {"/Asset/Inert"};
  panel.Update(state, size);
  Require(panel.bounds("avatar-physics-sections").size.height > before,
      "normalized damping and inert joints must be listed");
  // Hundreds of notes keep their tables' height, and still prepare.
  for (int i = 0; i < 400; ++i) {
    avatar.inert_joints.push_back("/Asset/physics/joints/joint_" + std::to_string(i));
    avatar.diagnostics.emplace_back("a note about source data that nothing applies " + std::to_string(i), 1);
  }
  panel.Update(state, size);
  Require(panel.bounds("avatar-notes").size.height <= 240 &&
              panel.bounds("avatar-admission-notes").size.height <= 240,
      "long lists must scroll inside their tables");
  // More characters than Kumihimo's default limit of 4,096.
  for (int i = 0; i < 1000; ++i) avatar.error += "refused ";
  panel.Update(state, size);
  (void)panel.Prepare(1.0F, {1});

  state.avatar = nullptr;
  panel.Update(state, size);
  Require(missing("avatar-play") && !missing("animation-play"),
      "the stage's transport must come back without the avatar");
}

int main() {
  try {
    PanelContract();
    EditingContract();
    SceneContract();
    SkeletonContract();
    ShadowContract();
    TimingContract();
    CompositeContract();
    VisibilityContract();
    AvatarContract();
    RefreshContract();
    std::cout << "Kumihimo workspace layout, input and composite contracts passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
