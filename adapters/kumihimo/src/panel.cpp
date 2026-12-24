// SPDX-License-Identifier: Apache-2.0
#include "panel.hpp"

#include "embedded_views.hpp"

#include <kumihimo/input/pointer.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/ui/view_source.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace toon_kumihimo {
namespace {

namespace ui = kumihimo::authoring;

constexpr std::size_t kIntervals = 120;
constexpr float kSidebar = 300.0F;

template <class T>
T Require(kumihimo::Result<T> result, const char* operation) {
  if (!result) {
    for (const auto& d : result.diagnostics)
      std::cerr << d.code << " at '" << d.path << "': " << d.message << '\n';
    throw std::runtime_error(operation);
  }
  return std::move(*result.value);
}

template <class... Arguments>
std::string Format(const char* format, Arguments... arguments) {
  char text[128];
  std::snprintf(text, sizeof text, format, arguments...);
  return text;
}

bool Contains(kumihimo::Rect rect, kumihimo::Point point) {
  return point.x >= rect.origin.x && point.y >= rect.origin.y &&
         point.x < rect.origin.x + rect.size.width &&
         point.y < rect.origin.y + rect.size.height;
}

ui::ViewRecord Stat(std::string key, std::string name, std::string value) {
  return {{"key", std::move(key)}, {"name", std::move(name)}, {"value", std::move(value)}};
}

ui::ViewRecord Count(std::string key, std::string name, const UploadCount& count) {
  return {{"key", std::move(key)}, {"name", std::move(name)},
      {"last", std::to_string(count.last)}, {"session", std::to_string(count.session)}};
}

// The sources embedded at build time, or those of a folder for live edits.
ui::ViewSources Sources(std::filesystem::path folder) {
  return [folder = std::move(folder)](std::string_view file) -> std::optional<std::string> {
    if (!folder.empty()) {
      std::ifstream in(folder / std::filesystem::path(std::string(file)), std::ios::binary);
      if (!in) return std::nullopt;
      return std::string(std::istreambuf_iterator<char>(in), {});
    }
    for (const auto& view : views::kViews) {
      if (view.file == file) return std::string(view.source);
    }
    return std::nullopt;
  };
}

std::uint32_t Resolution(const std::string& key) {
  return key == "r512" ? 512U : key == "r1024" ? 1024U : key == "r4096" ? 4096U : 2048U;
}

std::string SamplesKey(std::uint32_t samples) {
  return samples >= 8 ? "x8" : samples >= 4 ? "x4" : samples >= 2 ? "x2" : "x1";
}

std::uint32_t Samples(const std::string& key) {
  return key == "x8" ? 8U : key == "x4" ? 4U : key == "x2" ? 2U : 1U;
}

// The ColorPicker edits sRGB-encoded HSV; the renderer clears in linear RGB.
kumihimo::HsvColor Hsv(Toon::Float3 linear) {
  const auto encode = [](float value) {
    return static_cast<float>(kumihimo::linear_to_srgb(value));
  };
  return kumihimo::to_hsv({encode(linear.x), encode(linear.y), encode(linear.z), 1});
}

Toon::Float3 Linear(const kumihimo::HsvColor& hsv) {
  const auto color = kumihimo::to_color(hsv);
  const auto decode = [](float value) {
    return static_cast<float>(kumihimo::srgb_to_linear(value));
  };
  return {decode(color.r), decode(color.g), decode(color.b)};
}

// A NumberInput's draft: a single-line edit state with an owner of its own,
// which the runtime numbers.
kumihimo::TextEditState Draft(ui::Runtime& runtime, float value) {
  return Require(runtime.text_edit_state(Format("%.2f", static_cast<double>(value))),
      "key direction draft rejected");
}

Toon::MaterialDebug MaterialView(const std::string& key) {
  using M = Toon::MaterialDebug;
  return key == "base_color" ? M::BaseColor
       : key == "normal"     ? M::Normal
       : key == "direct"     ? M::DirectLight
       : key == "ambient"    ? M::Ambient
       : key == "shadow"     ? M::Shadow
                             : M::Surface;
}

} // namespace

// The names the workspace view reads, binds and requests, as runtime states.
struct Panel::Names {
  Names(ui::Runtime& r, std::uint32_t samples)
      : scene(r.state<std::string>("scene", "")),
        device(r.state<std::string>("device", "")),
        mode(r.state<std::string>("mode", "")),
        path(r.state<std::string>("path", "")),
        summary(r.state<std::string>("summary", "")),
        frame_rows(r.state<std::vector<ui::ViewRecord>>("frame_rows", {})),
        shadow_rows(r.state<std::vector<ui::ViewRecord>>("shadow_rows", {})),
        draw_rows(r.state<std::vector<ui::ViewRecord>>("draw_rows", {})),
        upload_rows(r.state<std::vector<ui::ViewRecord>>("upload_rows", {})),
        session_rows(r.state<std::vector<ui::ViewRecord>>("session_rows", {})),
        frame_series(r.state<std::vector<ui::PlotSeries>>("frame_series", {})),
        min_inspector(r.state<float>("min_inspector", 176.0F)),
        min_scene(r.state<float>("min_scene", 96.0F)),
        handle(r.state<float>("handle", 8.0F)),
        scrollbar_hovered(r.state<bool>("scrollbar_hovered", false)),
        scrollbar_focused(r.state<bool>("scrollbar_focused", false)),
        sidebar(r.state<float>("sidebar", kSidebar)),
        rendering_open(r.state<bool>("rendering_open", true)),
        background_section_open(r.state<bool>("background_section_open", false)),
        shadows_open(r.state<bool>("shadows_open", true)),
        lighting_open(r.state<bool>("lighting_open", false)),
        frame_open(r.state<bool>("frame_open", false)),
        draws_open(r.state<bool>("draws_open", false)),
        uploads_open(r.state<bool>("uploads_open", false)),
        session_open(r.state<bool>("session_open", false)),
        msaa(r.state<std::string>("msaa", SamplesKey(samples))),
        background(r.state<kumihimo::HsvColor>("background", Hsv(RenderSettings{}.background))),
        background_open(r.state<bool>("background_open", false)),
        outlines(r.state<bool>("outlines", true)),
        shadows(r.state<bool>("shadows", true)),
        mmd_self_shadow(r.state<bool>("mmd_self_shadow", true)),
        mmd_morph_tints(r.state<bool>("mmd_morph_tints", false)),
        shadow_resolution(r.state<std::string>("shadow_resolution", "r2048")),
        depth_bias(r.state<float>("depth_bias", Toon::ShadowSettings{}.depth_bias)),
        normal_bias(r.state<float>("normal_bias", Toon::ShadowSettings{}.normal_bias)),
        filter_radius(r.state<float>("filter_radius", Toon::ShadowSettings{}.filter_radius)),
        scene_lights(r.state<bool>("scene_lights", true)),
        key_x(r.state<float>("key_x", Toon::LightingDebug{}.key_direction.x)),
        key_y(r.state<float>("key_y", Toon::LightingDebug{}.key_direction.y)),
        key_z(r.state<float>("key_z", Toon::LightingDebug{}.key_direction.z)),
        key_x_draft(r.state<kumihimo::TextEditState>("key_x_draft", Draft(r, Toon::LightingDebug{}.key_direction.x))),
        key_y_draft(r.state<kumihimo::TextEditState>("key_y_draft", Draft(r, Toon::LightingDebug{}.key_direction.y))),
        key_z_draft(r.state<kumihimo::TextEditState>("key_z_draft", Draft(r, Toon::LightingDebug{}.key_direction.z))),
        direct_strength(r.state<float>("direct_strength", 1.0F)),
        ambient_strength(r.state<float>("ambient_strength", 1.0F)),
        material_view(r.state<std::string>("material_view", "surface")),
        material_view_open(r.state<bool>("material_view_open", false)),
        animated(r.state<bool>("animated", false)),
        time_slider(r.state<bool>("time_slider", false)),
        play_label(r.state<std::string>("play_label", "Play")),
        time_start(r.state<float>("time_start", 0.0F)),
        time_end(r.state<float>("time_end", 1.0F)),
        time_line(r.state<std::string>("time_line", "")),
        syncs(r.state<std::string>("syncs", "")),
        animation_open(r.state<bool>("animation_open", true)),
        time(r.state<float>("time", 0.0F)),
        speed(r.state<float>("speed", 1.0F)),
        loop(r.state<bool>("loop", true)) {}

  kumihimo::Signal<std::string> scene, device, mode, path, summary;
  kumihimo::Signal<std::vector<ui::ViewRecord>> frame_rows, shadow_rows, draw_rows, upload_rows,
      session_rows;
  kumihimo::Signal<std::vector<ui::PlotSeries>> frame_series;
  kumihimo::Signal<float> min_inspector, min_scene, handle;
  kumihimo::Signal<bool> scrollbar_hovered, scrollbar_focused;
  kumihimo::Signal<float> sidebar;
  kumihimo::Signal<bool> rendering_open, background_section_open, shadows_open, lighting_open,
      frame_open, draws_open, uploads_open, session_open;
  kumihimo::Signal<std::string> msaa;
  kumihimo::Signal<kumihimo::HsvColor> background;
  kumihimo::Signal<bool> background_open;
  kumihimo::Signal<bool> outlines, shadows, mmd_self_shadow, mmd_morph_tints;
  kumihimo::Signal<std::string> shadow_resolution;
  kumihimo::Signal<float> depth_bias, normal_bias, filter_radius;
  kumihimo::Signal<bool> scene_lights;
  kumihimo::Signal<float> key_x, key_y, key_z;
  kumihimo::Signal<kumihimo::TextEditState> key_x_draft, key_y_draft, key_z_draft;
  kumihimo::Signal<float> direct_strength, ambient_strength;
  kumihimo::Signal<std::string> material_view;
  kumihimo::Signal<bool> material_view_open;
  kumihimo::Signal<bool> animated, time_slider;
  kumihimo::Signal<std::string> play_label;
  kumihimo::Signal<float> time_start, time_end;
  kumihimo::Signal<std::string> time_line, syncs;
  kumihimo::Signal<bool> animation_open;
  kumihimo::Signal<float> time, speed;
  kumihimo::Signal<bool> loop;
};

Panel::Panel(std::uint32_t samples, std::filesystem::path views) : theme_(kumihimo::dark_theme()) {
  // The views style everything they show (theme.kumihimo), and the widgets
  // they compose read the theme's tokens, so the host gives no sheet.
  runtime_ = std::make_unique<ui::Runtime>(ui::RuntimeOptions{
      .viewport = {640, 360}, .text = &text_, .theme = &theme_});
  for (const auto& [name, font] : Text::fonts()) runtime_->font(name, font);
  names_ = std::make_unique<Names>(*runtime_, samples);
  const auto command = [&](const char* id, const char* label, std::function<void(ui::Change&)> run) {
    (void)Require(runtime_->command(ui::Command(id, label).run(std::move(run))),
        "workspace command rejected");
  };
  const auto request = [this](PanelAction action) {
    return [this, action](ui::Change&) { requested_.push_back(action); };
  };
  command("toon.switch_path", "Switch path", request(PanelAction::SwitchPath));
  command("toon.reset_camera", "Reset camera", request(PanelAction::ResetCamera));
  command("toon.zoom_in", "Zoom in", request(PanelAction::ZoomIn));
  command("toon.zoom_out", "Zoom out", request(PanelAction::ZoomOut));
  command("toon.play", "Play or pause", request(PanelAction::TogglePlayback));
  command("toon.seek_start", "Go to start", request(PanelAction::SeekStart));
  command("toon.step_back", "Step back", request(PanelAction::StepBack));
  command("toon.step_forward", "Step forward", request(PanelAction::StepForward));
  command("toon.reset_shadows", "Reset shadow settings", [this](ui::Change& change) {
    const Toon::ShadowSettings defaults;
    change.set(names_->shadow_resolution, std::string("r2048"));
    change.set(names_->depth_bias, defaults.depth_bias);
    change.set(names_->normal_bias, defaults.normal_bias);
    change.set(names_->filter_radius, defaults.filter_radius);
  });
  command("toon.reset_lighting", "Reset lighting and material", [this](ui::Change& change) {
    const Toon::LightingDebug defaults;
    change.set(names_->scene_lights, defaults.scene_lights);
    change.set(names_->key_x, defaults.key_direction.x);
    change.set(names_->key_y, defaults.key_direction.y);
    change.set(names_->key_z, defaults.key_direction.z);
    // New drafts, of owners the earlier ones never had.
    change.set(names_->key_x_draft, Draft(*runtime_, defaults.key_direction.x));
    change.set(names_->key_y_draft, Draft(*runtime_, defaults.key_direction.y));
    change.set(names_->key_z_draft, Draft(*runtime_, defaults.key_direction.z));
    change.set(names_->direct_strength, defaults.direct_scale);
    change.set(names_->ambient_strength, defaults.ambient_scale);
    change.set(names_->material_view, std::string("surface"));
  });
  // The runtime requests the Inspector's offset itself before this runs.
  command("toon.scroll", "Scroll inspector", [](ui::Change&) {});

  const auto sources = Sources(std::move(views));
  const auto workspace = sources("workspace.kumihimo");
  if (!workspace) throw std::runtime_error("workspace.kumihimo not found");
  const auto view = Require(ui::Runtime::load_view(*workspace, "workspace.kumihimo", sources),
      "workspace view rejected");
  Take(runtime_->mount(view), "workspace mount rejected");
}

Panel::~Panel() = default;

void Panel::Take(kumihimo::Result<ui::RuntimeUpdate> update, const char* operation) {
  (void)Require(std::move(update), operation);
}

void Panel::Update(const PanelState& state, kumihimo::Size viewport) {
  state_ = state;
  intervals_.push_back(state.frame_ms);
  while (intervals_.size() > kIntervals) intervals_.pop_front();
  std::vector<double> sorted(intervals_.begin(), intervals_.end());
  std::sort(sorted.begin(), sorted.end());
  const double mean = sorted.empty() ? 0.0
      : std::accumulate(sorted.begin(), sorted.end(), 0.0) / static_cast<double>(sorted.size());
  const double p99 = sorted.empty() ? 0.0
      : sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(0.99 * static_cast<double>(sorted.size())))];

  const float handle = std::min(8.0F, viewport.width * 0.05F);
  const float available = std::max(0.0F, viewport.width - handle);
  Take(runtime_->update([&](ui::Change& change) {
    const auto& n = *names_;
    change.set(n.scene, state.scene);
    change.set(n.device, state.device);
    change.set(n.mode, Format("%u x %u  %ux MSAA", state.width, state.height, state.samples));
    change.set(n.path, std::string(state.handoff ? "GPU handoff" : "CPU readback"));
    // The native overlay's frame line, always in view.
    change.set(n.summary, Format("Frame %llu  %.2f ms  %.0f fps",
        static_cast<unsigned long long>(state.frame), mean, mean > 0 ? 1000.0 / mean : 0.0));
    change.set(n.frame_rows, std::vector<ui::ViewRecord>{
        Stat("frame", "Frame", std::to_string(state.frame)),
        Stat("interval", "Host frame", Format("%.2f ms  %.0f fps", mean, mean > 0 ? 1000.0 / mean : 0.0)),
        Stat("p99", "Host p99", Format("%.2f ms", p99)),
        Stat("render", "Render call", Format("%.2f ms", state.render_ms)),
        Stat("gpu", "GPU", state.gpu_timing ? Format("%.2f ms", state.gpu_ms) : std::string("no timestamps")),
        Stat("readback", "Readback", Format("%llu bytes", static_cast<unsigned long long>(state.readback_bytes))),
        Stat("ring", "Ring generation", std::to_string(state.generation))});
    change.set(n.shadow_rows, std::vector<ui::ViewRecord>{
        Stat("views", "Views", Format("%u, %u lights without one", state.shadow_views, state.shadow_unviewed)),
        Stat("texels", "Texels", Format("%u x %u, %u layers", state.shadow_resolution,
                                     state.shadow_resolution, state.shadow_layers)),
        Stat("memory", "Memory", Format("%.1f MiB", static_cast<double>(state.shadow_memory_bytes) / 1048576.0))});
    change.set(n.draw_rows, std::vector<ui::ViewRecord>{
        Stat("meshes", "Meshes", std::to_string(state.meshes)),
        Stat("lights", "Scene lights", std::to_string(state.lights)),
        Stat("outlines", "Hull draws", std::to_string(state.outline_draws)),
        Stat("casters", "Shadow casters", std::to_string(state.shadow_caster_draws))});
    change.set(n.upload_rows, std::vector<ui::ViewRecord>{
        Count("topology", "topology", state.topology), Count("points", "points", state.points),
        Count("materials", "materials", state.materials), Count("textures", "textures", state.textures),
        Count("skins", "skins", state.skins), Count("poses", "poses", state.poses),
        Count("morphs", "morph targets", state.morphs),
        Count("morph-weights", "morph weights", state.morph_weights)});
    change.set(n.session_rows, std::vector<ui::ViewRecord>{
        Stat("frames", "Frames rendered", std::to_string(state.frames_rendered)),
        Stat("pipelines", "Pipelines", std::to_string(state.pipelines_created)),
        Stat("slots", "Ring slots", Format("%u, %u held", state.slots, state.held)),
        Stat("handed-off", "Handed off", std::to_string(state.frames_handed_off)),
        Stat("release-waits", "Release waits", std::to_string(state.release_waits)),
        Stat("validation", "Validation", Format("%s, %u message(s)", state.validation ? "on" : "off",
                                             state.validation_messages))});
    ui::PlotSeries interval{"interval", "Host frame", {}, {0.45F, 0.7F, 1.0F, 1.0F}};
    for (const double value : intervals_) interval.values.emplace_back(value);
    change.set(n.frame_series, std::vector<ui::PlotSeries>{std::move(interval)});
    // The time code Slider shows whole codes of a range that has from one
    // to the Slider's 10000 stops; the line gives the exact time.
    const double codes = state.end - state.start;
    const bool whole = state.animated && codes >= 1 && codes <= 10000 &&
                       state.start == std::floor(state.start) && codes == std::floor(codes);
    change.set(n.animated, state.animated);
    change.set(n.time_slider, whole);
    change.set(n.play_label, std::string(state.playing ? "Pause" : "Play"));
    change.set(n.time_start, static_cast<float>(whole ? state.start : 0.0));
    change.set(n.time_end, static_cast<float>(whole ? state.end : 1.0));
    change.set(n.time, static_cast<float>(whole ? std::clamp(std::round(state.time), state.start, state.end) : 0.0));
    change.set(n.time_line, Format("%.3f of %g to %g, %g codes/s", state.time, state.start,
        state.end, state.codes_per_second));
    change.set(n.syncs, Format("Hydra syncs: %llu", static_cast<unsigned long long>(state.hydra_syncs)));
    change.set(n.handle, handle);
    change.set(n.min_inspector, std::min(176.0F, available * 0.55F));
    change.set(n.min_scene, std::min(96.0F, available * 0.45F));
  }), "workspace update rejected");
  if (viewport != size_) {
    // Pressed buttons carry over replacements by author ID; a new viewport is
    // this host's reason to cancel them.
    if (runtime_->pressed({1}) && !runtime_->captured()) {
      Take(runtime_->dispatch({time_, kumihimo::PointerCancel{{1}}},
               kumihimo::CommandSource::pointer),
          "workspace press cancel rejected");
    }
    Take(runtime_->resize(viewport), "workspace resize rejected");
    size_ = viewport;
  }
  Settle();
}

void Panel::Settle() {
  const auto split = runtime_->split("workspace");
  bool hovered = false;
  if (pointer_) {
    const auto presentation = runtime_->presentation();
    const auto hit = kumihimo::hit_test(presentation.hit(), *pointer_);
    hovered = hit && hit.value->target &&
              hit.value->target == presentation.tree.find("inspector-scrollbar-thumb");
  }
  const bool focused = runtime_->focused() == "inspector-scrollbar-thumb";
  const auto& n = *names_;
  if ((split && *split != n.sidebar.read()) || hovered != n.scrollbar_hovered.read() ||
      focused != n.scrollbar_focused.read()) {
    Take(runtime_->update([&](ui::Change& change) {
      if (split) change.set(n.sidebar, *split);
      change.set(n.scrollbar_hovered, hovered);
      change.set(n.scrollbar_focused, focused);
    }), "workspace settle rejected");
  }
}

std::vector<PanelAction> Panel::Dispatch(const kumihimo::InputEvent& event) {
  const auto errors = kumihimo::validate(event);
  if (!errors.empty()) (void)Require(kumihimo::Result<bool>{std::nullopt, errors}, "workspace input rejected");
  auto source = kumihimo::CommandSource::keyboard;
  std::visit([&](const auto& data) {
    using T = std::decay_t<decltype(data)>;
    if constexpr (std::is_same_v<T, kumihimo::PointerMove> ||
                  std::is_same_v<T, kumihimo::PointerDown> || std::is_same_v<T, kumihimo::PointerUp>) {
      pointer_ = data.position;
      source = kumihimo::CommandSource::pointer;
    } else if constexpr (std::is_same_v<T, kumihimo::PointerCancel>) {
      pointer_.reset();
      source = kumihimo::CommandSource::pointer;
    } else if constexpr (std::is_same_v<T, kumihimo::Scroll>) {
      source = kumihimo::CommandSource::pointer;
    }
  },
      event.data);
  requested_.clear();
  time_ = event.timestamp;
  const float shown = names_->time.read();
  // An arrow key reaches the focused control first, such as a Slider, which
  // steps by keys; one that no control takes moves focus as Navigate.
  bool consumed = false;
  if (const auto* navigate = std::get_if<kumihimo::Navigate>(&event.data)) {
    using D = kumihimo::Direction;
    const auto key = navigate->direction == D::left ? kumihimo::Key::left
                   : navigate->direction == D::right ? kumihimo::Key::right
                   : navigate->direction == D::up    ? kumihimo::Key::up
                                                     : kumihimo::Key::down;
    consumed = Require(runtime_->dispatch({event.timestamp, kumihimo::KeyDown{key, {}, navigate->repeat}}, source),
        "workspace input failed").consumed;
  }
  if (!consumed) Take(runtime_->dispatch(event, source), "workspace input failed");
  // Only input moves the Slider between the host's updates.
  if (names_->time.read() != shown) requested_.push_back(PanelAction::Seek);
  Settle();
  return std::exchange(requested_, {});
}

RenderSettings Panel::settings() const {
  const auto& n = *names_;
  RenderSettings settings;
  settings.samples = Samples(n.msaa.read());
  settings.background = Linear(n.background.read());
  settings.outlines = n.outlines.read();
  settings.shadows = n.shadows.read();
  settings.mmd_self_shadow = n.mmd_self_shadow.read();
  settings.mmd_morph_tints = n.mmd_morph_tints.read();
  settings.shadow_settings.resolution = Resolution(n.shadow_resolution.read());
  settings.shadow_settings.depth_bias = n.depth_bias.read();
  settings.shadow_settings.normal_bias = n.normal_bias.read();
  settings.shadow_settings.filter_radius = n.filter_radius.read();
  settings.lighting.scene_lights = n.scene_lights.read();
  settings.lighting.direct_scale = n.direct_strength.read();
  settings.lighting.ambient_scale = n.ambient_strength.read();
  settings.lighting.key_direction = {n.key_x.read(), n.key_y.read(), n.key_z.read()};
  settings.lighting.material = MaterialView(n.material_view.read());
  settings.playback_speed = n.speed.read();
  settings.loop = n.loop.read();
  return settings;
}

double Panel::seek_time() const {
  return names_->time.read();
}

std::optional<kumihimo::ExternalTextureRequest> Panel::SceneRequest(float scale) const {
  const auto requests = Require(runtime_->external_texture_requests(scale),
      "workspace texture requests failed");
  for (const auto& request : requests) {
    if (request.name == "scene" && request.extent.width > 0 && request.extent.height > 0)
      return request;
  }
  return std::nullopt;
}

void Panel::BindScene(kumihimo::ImageHandle image, kumihimo::TextureExtent extent) {
  Take(runtime_->bind_external_textures({{"scene", image, extent}}), "scene binding rejected");
}

const kumihimo::UiDrawList& Panel::paint() const {
  return runtime_->frame();
}

kumihimo::GlyphAtlasFrame Panel::Prepare(float scale, kumihimo::ImageHandle first) {
  return Require(text_.Prepare(paint(), scale, first), "workspace glyph atlas rejected");
}

kumihimo::Rect Panel::bounds(const char* id) const {
  const auto presentation = runtime_->presentation();
  if (const auto node = presentation.tree.find(id)) {
    for (const auto& box : presentation.layout.boxes) {
      if (box.node == *node) return box.border_box;
    }
  }
  throw std::runtime_error(std::string("missing workspace geometry: ") + id);
}

bool Panel::IsScenePoint(kumihimo::Point position) const {
  const auto presentation = runtime_->presentation();
  const auto target = Require(kumihimo::hit_test(presentation.hit(), position), "workspace hit test failed").target;
  return target && (target == presentation.tree.find("scene") || target == presentation.tree.find("viewport"));
}

std::optional<std::string> Panel::focused() const {
  return runtime_->focused();
}

bool Panel::resizing() const {
  return runtime_->captured() == "workspace";
}

bool Panel::scrolling() const {
  const auto captured = runtime_->captured();
  return captured && captured->starts_with("inspector-scrollbar");
}

bool Panel::HitsSplitter(kumihimo::Point position) const {
  return Contains(bounds("workspace-handle"), position);
}

float Panel::sidebar_size() const {
  return runtime_->split("workspace").value_or(names_->sidebar.read());
}

float Panel::inspector_scroll() const {
  const auto box = runtime_->scroll("inspector");
  return box ? box->geometry.offset.y : 0.0F;
}

} // namespace toon_kumihimo
