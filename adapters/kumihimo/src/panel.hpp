// SPDX-License-Identifier: Apache-2.0
// The Kumihimo host's workspace: an Inspector beside the scene pane, the
// counterpart of the native viewport's Telemetry window. Its UI is the
// .kumihimo views in views/, mounted on a Kumihimo runtime that routes their
// input; the panel supplies their states, measurements and commands.
#pragma once

#include "avatar_runtime.hpp"
#include "scene_counts.hpp"
#include "skeleton_debug.hpp"
#include "telemetry.hpp"
#include "text.hpp"

#include <kumihimo/input/event.hpp>
#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/runtime.hpp>

#include <toon/backend.hpp>
#include <toon/extraction.hpp>
#include <toon/vulkan_handoff.hpp>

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
  // Whether to bring measurements and lists of evaluated values up to date.
  // Off, they keep what they show until the next update after input.
  bool refresh = true;
  std::string scene;
  // Why the last Open File failed; empty after a stage opened.
  std::string open_error;
  // Where the last P capture went, or why it failed; empty before one.
  std::string capture;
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
  // What each tile of the last frame's shadow previews shows; none on the
  // readback path, or while the panel does not ask for them.
  std::vector<Toon::HandoffShadowView> shadow_tiles;
  // Draws of the last frame.
  std::size_t meshes = 0;
  std::size_t lights = 0;
  Toon::viewport::SceneCounts counts;
  Toon::OffscreenDrawCounts draws;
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
  std::uint32_t swapchain_recreates = 0;
  std::uint32_t sample_changes = 0;
  bool validation = false;
  std::uint32_t validation_messages = 0;
  // The scene's evaluated values, which the Morphs section lists and edits;
  // null when there is no scene. Read during Update only.
  const Toon::FrameSnapshot* scene_values = nullptr;
  // The host's timing tables, as the native CPU, GPU and Latency tables
  // show them: one summary per row, refreshed a few times a second. The
  // rows are set again only when `timing_revision` changes.
  struct TimingRow {
    std::string key;
    std::string name;
    Toon::viewport::Summary summary;
  };
  std::uint64_t timing_revision = 0;
  std::vector<TimingRow> cpu_timing;
  std::vector<TimingRow> gpu_timing_rows;
  std::vector<TimingRow> latency_timing;
  // The stage's skeletons at the shown time, which the host reads only while
  // wants_skeletons(); null otherwise.
  const std::vector<Toon::viewport::SkeletonDebug>* skeletons = nullptr;
  // The live avatar's session, which then owns the motion instead of the
  // stage's time codes; null in a host or for a stage without one.
  const Toon::viewport::AvatarRuntimeStatus* avatar = nullptr;
};

// What the Skeleton section asks the host to draw over the scene: bones and
// joints when shown, every joint's name or only the highlighted one's.
struct SkeletonView {
  bool show = false;
  bool labels = false;
  std::string skeleton;  // The highlighted joint's skeleton path, or empty.
  std::string joint;     // The highlighted joint's name, or empty.
};

// A transient morph weight override the Morphs section asks for, as the
// native viewport's overlay asks: the mesh's whole weights, or nothing to
// release the override and follow the scene again.
struct MorphEdit {
  Toon::MeshId mesh = 0;
  std::optional<std::vector<float>> weights;
  bool operator==(const MorphEdit&) const = default;
};

// A transient material override the Materials section asks for: the
// material's whole values, or nothing to release the override.
struct MaterialEdit {
  Toon::MaterialId material = 0;
  std::optional<Toon::ToonMaterial> values;
};

// The overrides the Inspector asked for since the host last took them.
struct SceneEdits {
  std::vector<MorphEdit> morphs;
  std::vector<MaterialEdit> materials;
  [[nodiscard]] bool empty() const { return morphs.empty() && materials.empty(); }
};

// The render settings the Inspector's controls hold, applied to each frame's
// draw list as the native viewport applies its overlay's controls.
struct RenderSettings {
  // Samples per pixel the Inspector requests; the host rebuilds its renderer
  // when this differs from what it draws with.
  std::uint32_t samples = 4;
  // Behind the scene, as toon-viewport's compositor draws it: a colour, or a
  // checkerboard of two.
  Toon::CompositeBackground background;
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
  Seek,
  // The live avatar's session.
  ToggleAvatar,
  ResetAvatar,
  StopAvatar,
  // Open File: the host shows its file dialog.
  OpenFile };

// Which Inspector sections start open: the native viewport's choice, none or
// all. A measurement compares them.
enum class Sections { standard, closed, open };

class Panel {
public:
  // `samples` is the MSAA the host starts with. `views` names a folder
  // holding workspace.kumihimo and the files it imports; empty composes the
  // sources embedded at build time.
  explicit Panel(std::uint32_t samples = 4, std::filesystem::path views = {},
      Sections sections = Sections::standard);
  ~Panel();
  Panel(const Panel&) = delete;
  Panel& operator=(const Panel&) = delete;

  void Update(const PanelState& state, kumihimo::Size viewport);
  [[nodiscard]] std::vector<PanelAction> Dispatch(const kumihimo::InputEvent& event);

  [[nodiscard]] RenderSettings settings() const;
  // Requests an MSAA count as its radio option does; 1, 2, 4 or 8.
  void SetSamples(std::uint32_t samples);
  // Hides the Inspector, the toolbar and the skeleton's bones, so the scene
  // fills the window, or shows them again as they were.
  void SetHidden(bool hidden);
  [[nodiscard]] bool hidden() const;
  // Whether a text field has focus, which takes typed characters and the
  // editing keys instead of the host's shortcuts.
  [[nodiscard]] bool editing() const;
  // The time code the Slider holds, which a Seek action asks for.
  [[nodiscard]] double seek_time() const;
  // The overrides asked for since the last call; the host applies them to
  // its scene before the next Update.
  [[nodiscard]] SceneEdits TakeEdits();
  // What the scene pane needs from the renderer at `scale`: its content box
  // and the texels that cover it. Nothing while the pane has no area.
  [[nodiscard]] std::optional<kumihimo::ExternalTextureRequest> SceneRequest(float scale) const;
  // Whether the Shadow views section is on show, so the host should ask the
  // renderer for its previews.
  [[nodiscard]] bool wants_shadow_previews() const;
  // The slot of the Shadow views section that shows tile `view`.
  [[nodiscard]] static std::string ShadowSlot(std::size_t view);
  // Shows the "scene" slot's image in the scene pane, with the diagnostics
  // of its overlay over it and the toolbar above both, and the shadow
  // previews in theirs, from the next paint on; the host binds each frame's
  // images before painting it. A slot left out shows nothing.
  void BindTextures(std::vector<kumihimo::ExternalTexture> textures);
  [[nodiscard]] const kumihimo::UiDrawList& paint() const;
  // The runtime's profile of its updates, recorded only while on. Off by
  // default; it reads no clock while off.
  void Profile(bool on);
  [[nodiscard]] kumihimo::ProfilingSnapshot profile() const;
  // paint() with its Inter and JetBrains Mono text lowered to images of
  // atlas pages whose handles start at `first`.
  [[nodiscard]] kumihimo::GlyphAtlasFrame Prepare(float scale, kumihimo::ImageHandle first);
  // Skeleton: whether the host should read the stage's skeletons (the
  // section is open or bones are shown), and what to draw over the scene.
  [[nodiscard]] bool wants_skeletons() const;
  [[nodiscard]] SkeletonView skeleton_view() const;
  // A text run in the label face at `origin` (its top left), for the scene's
  // overlay.
  [[nodiscard]] std::optional<kumihimo::DrawGlyphRun> Label(
      std::string_view text, kumihimo::Point origin, kumihimo::Color color);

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
  // Records the runtime's updates for a measurement; outlives the runtime.
  std::unique_ptr<kumihimo::FrameProfiler> profiler_;
  std::unique_ptr<kumihimo::authoring::Runtime> runtime_;
  std::unique_ptr<Names> names_;
  std::vector<PanelAction> requested_;
  std::deque<double> intervals_;
  std::uint64_t timing_revision_ = 0;
  // Input arrived since the last Update.
  bool touched_ = true;
  // The runtime's notes the panel last listed.
  std::vector<std::pair<std::string, std::string>> shown_mismatches_;
  std::vector<std::pair<std::string, std::uint64_t>> shown_diagnostics_;
  std::optional<kumihimo::Point> pointer_;
  // The last dispatched event's time, for the panel's own cancel events.
  std::chrono::microseconds time_{0};
  PanelState state_;
  kumihimo::Size size_{};
  // The Inspector's offset while it is hidden.
  float hidden_scroll_ = 0;
  // Morphs: the mesh the section shows, the weight its Slider holds, the
  // weights the scene last showed it with and the meshes overridden.
  std::optional<Toon::MeshId> morph_mesh_;
  std::size_t morph_slot_ = 0;
  std::vector<float> morph_weights_;
  std::vector<Toon::MeshId> morph_overridden_;
  // Materials: the material the section shows, the values its MToon fields
  // last showed, the texture whose transform is among them and the material
  // they edit.
  std::optional<Toon::MaterialId> material_;
  bool material_editable_ = false;
  std::vector<float> material_shown_;
  std::size_t material_texture_ = 0;
  Toon::ToonMaterial material_base_;
  std::vector<Toon::MaterialId> material_overridden_;
  // Skeleton: the path of the one the section shows and its joints' names.
  std::optional<std::string> skeleton_;
  std::vector<std::string> joint_names_;
  SceneEdits edits_;
  // Brings the live avatar's sections in line with `avatar`.
  void AvatarRecords(const Toon::viewport::AvatarRuntimeStatus* avatar, bool refresh,
      kumihimo::authoring::Change& change);
  // The measurements and lists of values, shown when `refresh` or input asks.
  void MeasurementRecords(const PanelState& state, double mean, double p99,
      kumihimo::authoring::Change& change);
  // Brings the Skeleton section in line with `skeletons`.
  void SkeletonRecords(const std::vector<Toon::viewport::SkeletonDebug>* skeletons,
      kumihimo::authoring::Change& change);
  // Brings the Morphs section's records and selection in line with `scene`.
  void MorphRecords(const Toon::FrameSnapshot* scene, kumihimo::authoring::Change& change);
  // Brings the Materials section in line with `scene`; drafts of values the
  // scene changed are seeded again, others keep what is being typed.
  void MaterialRecords(const Toon::FrameSnapshot* scene, kumihimo::authoring::Change& change);
};

} // namespace toon_kumihimo
