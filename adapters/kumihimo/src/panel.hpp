// SPDX-License-Identifier: Apache-2.0
// The Kumihimo host's workspace: an Inspector beside the scene pane, the
// counterpart of the native viewport's Telemetry window. Its UI is the
// .kumihimo views in views/, mounted on a Kumihimo runtime that routes their
// input; the panel supplies their states, measurements and commands.
#pragma once

#include "text.hpp"

#include <kumihimo/input/event.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/runtime.hpp>

#include <toon/extraction.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace toon_kumihimo {

// Upload counts of one kind: the last frame's and the session's.
struct UploadCount {
  std::uint64_t last = 0;
  std::uint64_t session = 0;
};

// What the Inspector shows; the host fills it each frame.
struct PanelState {
  std::string scene;
  std::string device;
  bool handoff = true;
  std::uint64_t frame = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t samples = 1;
  std::uint64_t generation = 0;
  double frame_ms = 0;
  double render_ms = 0;
  bool gpu_timing = false;
  double gpu_ms = 0;
  std::uint64_t readback_bytes = 0;
  // Animation: the stage's authored time range, when it has one, the time
  // code shown and the Hydra syncs that evaluated a time.
  bool animated = false;
  bool playing = false;
  double time = 0;
  double start = 0;
  double end = 0;
  double codes_per_second = 24;
  std::uint64_t hydra_syncs = 0;
  // Shadow views, as OffscreenStatistics counts them.
  std::uint32_t shadow_views = 0;
  std::uint32_t shadow_unviewed = 0;
  std::uint32_t shadow_resolution = 0;
  std::uint32_t shadow_layers = 0;
  std::uint64_t shadow_memory_bytes = 0;
  // Draws of the last frame.
  std::size_t meshes = 0;
  std::size_t lights = 0;
  std::uint32_t outline_draws = 0;
  std::uint32_t shadow_caster_draws = 0;
  // Uploads by kind.
  UploadCount topology, points, materials, textures, skins, poses, morphs, morph_weights;
  // Session.
  std::uint64_t frames_rendered = 0;
  std::uint32_t pipelines_created = 0;
  std::uint32_t slots = 0;
  std::uint32_t held = 0;
  std::uint64_t frames_handed_off = 0;
  std::uint64_t release_waits = 0;
  bool validation = false;
  std::uint32_t validation_messages = 0;
};

// The render settings the Inspector's controls hold, applied to each frame's
// draw list as the native viewport applies its overlay's controls.
struct RenderSettings {
  // Samples per pixel the Inspector requests; the host rebuilds its renderer
  // when this differs from what it draws with.
  std::uint32_t samples = 4;
  // The scene's clear colour, linear RGB.
  Toon::Float3 background{0.05F, 0.10F, 0.15F};
  bool outlines = true;
  bool shadows = true;
  bool mmd_self_shadow = true;
  bool mmd_morph_tints = false;
  Toon::ShadowSettings shadow_settings;
  Toon::LightingDebug lighting;
  // Playback, which the host's transport applies before advancing.
  double playback_speed = 1;
  bool loop = true;
};

enum class PanelAction { SwitchPath,
  ResetCamera,
  ZoomIn,
  ZoomOut,
  TogglePlayback,
  SeekStart,
  StepBack,
  StepForward,
  // The time code Slider moved: seek to seek_time().
  Seek };

class Panel {
public:
  // `samples` is the MSAA the host starts with. `views` names a folder
  // holding workspace.kumihimo and the files it imports; empty composes the
  // sources embedded at build time.
  explicit Panel(std::uint32_t samples = 4, std::filesystem::path views = {});
  ~Panel();
  Panel(const Panel&) = delete;
  Panel& operator=(const Panel&) = delete;

  void Update(const PanelState& state, kumihimo::Size viewport);
  [[nodiscard]] std::vector<PanelAction> Dispatch(const kumihimo::InputEvent& event);

  [[nodiscard]] RenderSettings settings() const;
  // The time code the Slider holds, which a Seek action asks for.
  [[nodiscard]] double seek_time() const;
  // What the scene pane needs from the renderer at `scale`: its content box
  // and the texels that cover it. Nothing while the pane has no area.
  [[nodiscard]] std::optional<kumihimo::ExternalTextureRequest> SceneRequest(float scale) const;
  // Shows `image` in the scene pane, under its toolbar, from the next paint
  // on; the host binds each frame's image before painting it.
  void BindScene(kumihimo::ImageHandle image, kumihimo::TextureExtent extent);
  [[nodiscard]] const kumihimo::UiDrawList& paint() const;
  // paint() with its Inter and JetBrains Mono text lowered to images of
  // atlas pages whose handles start at `first`.
  [[nodiscard]] kumihimo::GlyphAtlasFrame Prepare(float scale, kumihimo::ImageHandle first);

  [[nodiscard]] kumihimo::Rect bounds(const char* id) const;
  [[nodiscard]] kumihimo::Rect viewport() const {
    return bounds("scene");
  }
  [[nodiscard]] bool IsScenePoint(kumihimo::Point position) const;
  // The divider or the Inspector scrollbar's thumb holds the primary pointer.
  [[nodiscard]] bool resizing() const;
  // Author ID of the focused control, when it has one.
  [[nodiscard]] std::optional<std::string> focused() const;
  [[nodiscard]] bool scrolling() const;
  [[nodiscard]] bool HitsSplitter(kumihimo::Point position) const;
  [[nodiscard]] float sidebar_size() const;
  // The Inspector's accepted, layout-clamped scroll offset.
  [[nodiscard]] float inspector_scroll() const;

private:
  struct Names;
  void Take(kumihimo::Result<kumihimo::authoring::RuntimeUpdate> update, const char* operation);
  // Brings the states the view is composed from in line with what the
  // accepted presentation shows: the clamped divider and the thumb's hover
  // and focus.
  void Settle();

  Text text_;
  // Kumihimo's dark palette, which the widgets' looks and the views' tokens
  // read.
  kumihimo::Theme theme_;
  std::unique_ptr<kumihimo::authoring::Runtime> runtime_;
  std::unique_ptr<Names> names_;
  std::vector<PanelAction> requested_;
  std::deque<double> intervals_;
  std::optional<kumihimo::Point> pointer_;
  // The last dispatched event's time, for the panel's own cancel events.
  std::chrono::microseconds time_{0};
  PanelState state_;
  kumihimo::Size size_{};
};

} // namespace toon_kumihimo
