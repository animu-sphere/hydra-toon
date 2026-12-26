// SPDX-License-Identifier: Apache-2.0
#include "panel.hpp"

#include "embedded_views.hpp"

#include <kumihimo/input/pointer.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/ui/view_source.hpp>

#include <algorithm>
#include <array>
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

// One timing row: mean, p95, max and standard deviation in milliseconds,
// to two places below 10 (the native table shows three, in a wider
// window), or dashes before the first sample.
std::vector<ui::ViewRecord> TimingRecords(const std::vector<PanelState::TimingRow>& rows) {
  std::vector<ui::ViewRecord> records;
  records.reserve(rows.size());
  for (const auto& row : rows) {
    const auto& s = row.summary;
    // Four characters at most, so five columns fit the sidebar.
    const auto value = [&](double ms) {
      if (s.count == 0) return std::string("--");
      return Format(ms >= 100.0 ? "%.0f" : ms >= 10.0 ? "%.1f" : "%.2f", ms);
    };
    records.push_back({{"key", row.key}, {"name", row.name}, {"mean", value(s.mean)},
        {"p95", value(s.p95)}, {"max", value(s.max)}, {"stddev", value(s.stddev)}});
  }
  return records;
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

// The last name of a joint's path: the sidebar has no room for the whole.
std::string Leaf(const std::string& joint) {
  return joint.substr(joint.rfind('/') + 1);
}

// Whether a section starts open: as the native viewport has it, or all of
// them closed or open.
bool Open(Sections sections, bool standard) {
  return sections == Sections::standard ? standard : sections == Sections::open;
}

// The material values the Materials section shows, as the native overlay's
// MaterialValues lists them: the values of every model, then MToon's and
// MMD's own. A colour is three linear components.
using Material = Toon::ToonMaterial;
enum class MaterialGroup { any, mtoon, mmd };
struct MaterialField {
  const char* key;
  const char* label;
  MaterialGroup group;
  Toon::Float3* (*color)(Material&);
  float* (*scalar)(Material&);
};
constexpr MaterialField kMaterialFields[] = {
    {"base_color", "Base colour (linear)", MaterialGroup::any, [](Material& m) { return &m.base_color; }, nullptr},
    {"alpha", "Alpha", MaterialGroup::any, nullptr, [](Material& m) { return &m.alpha; }},
    {"alpha_cutoff", "Alpha cutoff", MaterialGroup::any, nullptr, [](Material& m) { return &m.alpha_cutoff; }},
    {"emissive", "Emission (linear)", MaterialGroup::any, [](Material& m) { return &m.emissive; }, nullptr},
    {"normal_scale", "Normal scale", MaterialGroup::any, nullptr, [](Material& m) { return &m.normal_scale; }},
    {"outline_width", "Outline width", MaterialGroup::any, nullptr, [](Material& m) { return &m.outline_width; }},
    {"outline_color", "Outline colour (linear)", MaterialGroup::any, [](Material& m) { return &m.outline_color; }, nullptr},
    {"shade_color", "Shade colour", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.shade_color; }, nullptr},
    {"shading_shift", "Shading shift", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.shading_shift; }},
    {"shift_scale", "Shift texture scale", MaterialGroup::mtoon, nullptr,
        [](Material& m) { return &m.mtoon.shading_shift_texture_scale; }},
    {"toony", "Toony", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.shading_toony; }},
    {"gi_equalization", "GI equalization", MaterialGroup::mtoon, nullptr,
        [](Material& m) { return &m.mtoon.gi_equalization; }},
    {"matcap", "MatCap colour", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.matcap; }, nullptr},
    {"rim_color", "Rim colour", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.rim_color; }, nullptr},
    {"rim_power", "Rim power", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.rim_fresnel_power; }},
    {"rim_lift", "Rim lift", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.rim_lift; }},
    {"rim_mix", "Rim lighting mix", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.rim_lighting_mix; }},
    {"outline_mix", "Outline lighting mix", MaterialGroup::mtoon, nullptr,
        [](Material& m) { return &m.mtoon.outline_lighting_mix; }},
    {"uv_scroll_u", "UV scroll U", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.uv_scroll_x_speed; }},
    {"uv_scroll_v", "UV scroll V", MaterialGroup::mtoon, nullptr, [](Material& m) { return &m.mtoon.uv_scroll_y_speed; }},
    {"uv_rotation", "UV rotation speed", MaterialGroup::mtoon, nullptr,
        [](Material& m) { return &m.mtoon.uv_rotation_speed; }},
    {"specular_color", "Specular colour", MaterialGroup::mmd, [](Material& m) { return &m.mmd.specular_color; }, nullptr},
    {"specular_power", "Specular power", MaterialGroup::mmd, nullptr, [](Material& m) { return &m.mmd.specular_power; }},
    {"ambient_color", "Ambient colour", MaterialGroup::mmd, [](Material& m) { return &m.mmd.ambient_color; }, nullptr},
    {"edge_alpha", "Edge alpha", MaterialGroup::mmd, nullptr, [](Material& m) { return &m.mmd.edge_alpha; }},
};

// The textures a material samples, as the native overlay's MaterialTexture
// lists them: those of every model, then MToon's own. MToon's section edits
// the UV transform of the one chosen.
struct MaterialTexture {
  const char* key;
  const char* label;
  MaterialGroup group;
  Toon::ToonTextureRef* (*ref)(Material&);
};
constexpr MaterialTexture kMaterialTextures[] = {
    {"base", "Base", MaterialGroup::any, [](Material& m) { return &m.base_texture; }},
    {"emission", "Emission", MaterialGroup::any, [](Material& m) { return &m.emissive_texture; }},
    {"normal", "Normal", MaterialGroup::any, [](Material& m) { return &m.normal_texture; }},
    {"shade", "Shade", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.shade_texture; }},
    {"shift", "Shift", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.shading_shift_texture; }},
    {"matcap", "MatCap", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.matcap_texture; }},
    {"rim", "Rim", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.rim_multiply_texture; }},
    {"outline_width", "Outline width", MaterialGroup::mtoon, [](Material& m) { return &m.mtoon.outline_width_texture; }},
    {"uv_mask", "UV animation mask", MaterialGroup::mtoon,
        [](Material& m) { return &m.mtoon.uv_animation_mask_texture; }},
};

// A texture's UV transform, and the states that hold the chosen one's.
constexpr std::size_t kTransformValues = 5;
constexpr const char* kTransformStates[kTransformValues] = {
    "t_offset_u", "t_offset_v", "t_rotation", "t_scale_u", "t_scale_v"};
std::array<float*, kTransformValues> Transform(Toon::ToonTextureRef& ref) {
  return {&ref.offset.x, &ref.offset.y, &ref.rotation, &ref.scale.x, &ref.scale.y};
}

// The tints an MMD material morph evaluates to (material policy §11).
struct MaterialTint {
  const char* key;
  const char* label;
  Toon::ToonMaterial::MMD::TextureTint* (*tint)(Material&);
};
constexpr MaterialTint kMaterialTints[] = {
    {"texture_tint", "Texture tint", [](Material& m) { return &m.mmd.texture_tint; }},
    {"sphere_tint", "Sphere tint", [](Material& m) { return &m.mmd.sphere_tint; }},
    {"toon_tint", "Toon tint", [](Material& m) { return &m.mmd.toon_tint; }},
};

float& Component(Toon::Float3& value, std::size_t index) {
  return index == 0 ? value.x : index == 1 ? value.y : value.z;
}

// The runtime states of the values MToon edits, in table order: one per
// scalar and three per colour, then the chosen texture's transform, each with
// its draft.
std::vector<std::string> MaterialStateNames() {
  std::vector<std::string> names;
  for (const auto& field : kMaterialFields) {
    if (field.group == MaterialGroup::mmd) continue;
    if (field.color) {
      for (const char* component : {"_r", "_g", "_b"}) names.push_back(std::string("m_") + field.key + component);
    } else {
      names.push_back(std::string("m_") + field.key);
    }
  }
  names.insert(names.end(), std::begin(kTransformStates), std::end(kTransformStates));
  return names;
}

// The values those states hold for `material` and its `texture`, in the same
// order.
std::vector<float> MaterialFloats(Material material, std::size_t texture) {
  std::vector<float> values;
  for (const auto& field : kMaterialFields) {
    if (field.group == MaterialGroup::mmd) continue;
    if (field.color) {
      auto& color = *field.color(material);
      for (std::size_t i = 0; i < 3; ++i) values.push_back(Component(color, i));
    } else {
      values.push_back(*field.scalar(material));
    }
  }
  for (const float* value : Transform(*kMaterialTextures[texture].ref(material))) values.push_back(*value);
  return values;
}

Material WithFloats(Material material, std::size_t texture, const std::vector<float>& values) {
  std::size_t at = 0;
  for (const auto& field : kMaterialFields) {
    if (field.group == MaterialGroup::mmd) continue;
    if (field.color) {
      auto& color = *field.color(material);
      for (std::size_t i = 0; i < 3; ++i) Component(color, i) = values[at++];
    } else {
      *field.scalar(material) = values[at++];
    }
  }
  for (float* value : Transform(*kMaterialTextures[texture].ref(material))) *value = values[at++];
  return material;
}

std::string TextureName(const Toon::ToonTextureRef& ref) {
  return ref.texture == 0 ? std::string("none") : Format("Texture %u", ref.texture);
}

// A material's values as table rows, for a model the section does not edit.
std::vector<kumihimo::authoring::ViewRecord> MaterialRows(Material material) {
  std::vector<kumihimo::authoring::ViewRecord> rows;
  for (const auto& field : kMaterialFields) {
    if (field.group == MaterialGroup::mtoon ||
        (field.group == MaterialGroup::mmd && material.model != Toon::ToonShadingModel::MMD))
      continue;
    std::string value;
    if (field.color) {
      const auto& color = *field.color(material);
      value = Format("%.3f %.3f %.3f", static_cast<double>(color.x), static_cast<double>(color.y),
          static_cast<double>(color.z));
    } else {
      value = Format("%.3f", static_cast<double>(*field.scalar(material)));
    }
    rows.push_back({{"key", std::string(field.key)}, {"name", std::string(field.label)}, {"value", value}});
  }
  const auto row = [&](std::string key, std::string name, std::string value) {
    rows.push_back({{"key", std::move(key)}, {"name", std::move(name)}, {"value", std::move(value)}});
  };
  for (const auto& texture : kMaterialTextures) {
    if (texture.group == MaterialGroup::mtoon) continue;
    const auto& ref = *texture.ref(material);
    const std::string key = std::string("texture_") + texture.key;
    const std::string label = std::string(texture.label) + " texture";
    row(key, label, TextureName(ref));
    if (ref.texture == 0) continue;
    row(key + "_offset", label + " offset", Format("%.3f %.3f", static_cast<double>(ref.offset.x),
        static_cast<double>(ref.offset.y)));
    row(key + "_rotation", label + " rotation", Format("%.3f", static_cast<double>(ref.rotation)));
    row(key + "_scale", label + " scale", Format("%.3f %.3f", static_cast<double>(ref.scale.x),
        static_cast<double>(ref.scale.y)));
  }
  if (material.model != Toon::ToonShadingModel::MMD) return rows;
  for (const auto& tint : kMaterialTints) {
    const auto& value = *tint.tint(material);
    const auto vector = [](const Toon::Float4& v) {
      return Format("%.2f %.2f %.2f %.2f", static_cast<double>(v.x), static_cast<double>(v.y),
          static_cast<double>(v.z), static_cast<double>(v.w));
    };
    row(std::string(tint.key) + "_multiply", std::string(tint.label) + " multiply", vector(value.multiply));
    row(std::string(tint.key) + "_add", std::string(tint.label) + " add", vector(value.add));
  }
  return rows;
}

const char* ModelName(Toon::ToonShadingModel model) {
  return model == Toon::ToonShadingModel::MToon ? "MToon"
       : model == Toon::ToonShadingModel::MMD   ? "MMD"
                                                : "PreviewSurface";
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
  Names(ui::Runtime& r, std::uint32_t samples, Sections sections)
      : scene(r.state<std::string>("scene", "")),
        open_error(r.state<std::string>("open_error", "")),
        capture(r.state<std::string>("capture", "")),
        ui_hidden(r.state<bool>("ui_hidden", false)),
        device(r.state<std::string>("device", "")),
        mode(r.state<std::string>("mode", "")),
        path(r.state<std::string>("path", "")),
        summary(r.state<std::string>("summary", "")),
        frame_rows(r.state<std::vector<ui::ViewRecord>>("frame_rows", {})),
        shadow_rows(r.state<std::vector<ui::ViewRecord>>("shadow_rows", {})),
        shadow_tiles(r.state<std::vector<ui::ViewRecord>>("shadow_tiles", {})),
        shadow_note(r.state<std::string>("shadow_note", "")),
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
        rendering_open(r.state<bool>("rendering_open", Open(sections, true))),
        background_section_open(r.state<bool>("background_section_open", Open(sections, false))),
        shadows_open(r.state<bool>("shadows_open", Open(sections, true))),
        lighting_open(r.state<bool>("lighting_open", Open(sections, false))),
        frame_open(r.state<bool>("frame_open", Open(sections, false))),
        draws_open(r.state<bool>("draws_open", Open(sections, false))),
        uploads_open(r.state<bool>("uploads_open", Open(sections, false))),
        session_open(r.state<bool>("session_open", Open(sections, false))),
        msaa(r.state<std::string>("msaa", SamplesKey(samples))),
        background(r.state<kumihimo::HsvColor>("background", Hsv(RenderSettings{}.background.color))),
        background_open(r.state<bool>("background_open", false)),
        checkerboard(r.state<bool>("checkerboard", false)),
        alternate(r.state<kumihimo::HsvColor>("alternate", Hsv(RenderSettings{}.background.alternate))),
        alternate_open(r.state<bool>("alternate_open", false)),
        checker_size(r.state<float>("checker_size", static_cast<float>(RenderSettings{}.background.checker_size))),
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
        animation_open(r.state<bool>("animation_open", Open(sections, true))),
        time(r.state<float>("time", 0.0F)),
        speed(r.state<float>("speed", 1.0F)),
        loop(r.state<bool>("loop", true)),
        morphs_open(r.state<bool>("morphs_open", Open(sections, false))),
        morph_meshes(r.state<std::vector<ui::ViewRecord>>("morph_meshes", {})),
        morph_selected(r.state<bool>("morph_selected", false)),
        morph_status(r.state<std::string>("morph_status", "")),
        morph_mesh(r.state<std::string>("morph_mesh", "")),
        morph_slot(r.state<std::string>("morph_slot", "0")),
        morph_weight(r.state<float>("morph_weight", 0.0F)),
        morph_weight_label(r.state<std::string>("morph_weight_label", "Weight 0")),
        morph_rows(r.state<std::vector<ui::ViewRecord>>("morph_rows", {})),
        morph_overridden(r.state<bool>("morph_overridden", false)),
        morphs_overridden(r.state<bool>("morphs_overridden", false)),
        materials_open(r.state<bool>("materials_open", Open(sections, false))),
        material_list(r.state<std::vector<ui::ViewRecord>>("material_list", {})),
        material(r.state<std::string>("material", "")),
        material_selected(r.state<bool>("material_selected", false)),
        material_editable(r.state<bool>("material_editable", false)),
        material_status(r.state<std::string>("material_status", "")),
        material_lines(r.state<std::vector<std::string>>("material_lines", {})),
        material_rows(r.state<std::vector<ui::ViewRecord>>("material_rows", {})),
        material_textures(r.state<std::vector<ui::ViewRecord>>("material_textures", {})),
        material_texture(r.state<std::string>("material_texture", kMaterialTextures[0].key)),
        material_overridden(r.state<bool>("material_overridden", false)),
        morph_none(r.state<bool>("morph_none", true)),
        material_none(r.state<bool>("material_none", true)),
        skeleton_open(r.state<bool>("skeleton_open", Open(sections, false))),
        timing_open(r.state<bool>("timing_open", Open(sections, false))),
        cpu_timing(r.state<std::vector<ui::ViewRecord>>("cpu_timing", {})),
        gpu_timing(r.state<std::vector<ui::ViewRecord>>("gpu_timing", {})),
        latency_timing(r.state<std::vector<ui::ViewRecord>>("latency_timing", {})),
        gpu_timestamps(r.state<bool>("gpu_timestamps", false)),
        show_skeleton(r.state<bool>("show_skeleton", false)),
        joint_labels(r.state<bool>("joint_labels", false)),
        skeleton_list(r.state<std::vector<ui::ViewRecord>>("skeleton_list", {})),
        skeleton(r.state<std::string>("skeleton", "")),
        skeleton_none(r.state<bool>("skeleton_none", true)),
        skeleton_selected(r.state<bool>("skeleton_selected", false)),
        skeleton_status(r.state<std::string>("skeleton_status", "")),
        skeleton_error(r.state<std::string>("skeleton_error", "")),
        joint_rows(r.state<std::vector<ui::ViewRecord>>("joint_rows", {})),
        joint(r.state<std::string>("joint", "")),
        materials_overridden(r.state<bool>("materials_overridden", false)),
        avatar_live(r.state<bool>("avatar_live", false)),
        avatar_open(r.state<bool>("avatar_open", Open(sections, true))),
        avatar_runtime_open(r.state<bool>("avatar_runtime_open", Open(sections, false))),
        avatar_play_label(r.state<std::string>("avatar_play_label", "Play")),
        avatar_error(r.state<std::string>("avatar_error", "")),
        avatar_rows(r.state<std::vector<ui::ViewRecord>>("avatar_rows", {})),
        avatar_runtime_rows(r.state<std::vector<ui::ViewRecord>>("avatar_runtime_rows", {})),
        avatar_notes(r.state<std::vector<ui::ViewRecord>>("avatar_notes", {})),
        morph_min(r.state<float>("morph_min", 0.0F)),
        morph_max(r.state<float>("morph_max", 1.0F)),
        avatar_physics(r.state<bool>("avatar_physics", false)),
        avatar_admission_open(r.state<bool>("avatar_admission_open", Open(sections, false))),
        avatar_admission(r.state<std::string>("avatar_admission", "")),
        avatar_admission_notes(r.state<std::vector<ui::ViewRecord>>("avatar_admission_notes", {})),
        avatar_noted(r.state<bool>("avatar_noted", false)),
        avatar_admitted(r.state<bool>("avatar_admitted", false)) {
    for (const auto& name : MaterialStateNames()) {
      material_values.push_back(r.state<float>(name, 0.0F));
      material_drafts.push_back(r.state<kumihimo::TextEditState>(name + "_draft", Draft(r, 0.0F)));
    }
  }

  kumihimo::Signal<std::string> scene, open_error, capture;
  kumihimo::Signal<bool> ui_hidden;
  kumihimo::Signal<std::string> device, mode, path, summary;
  kumihimo::Signal<std::vector<ui::ViewRecord>> frame_rows, shadow_rows, shadow_tiles;
  kumihimo::Signal<std::string> shadow_note;
  kumihimo::Signal<std::vector<ui::ViewRecord>> draw_rows, upload_rows,
      session_rows;
  kumihimo::Signal<std::vector<ui::PlotSeries>> frame_series;
  kumihimo::Signal<float> min_inspector, min_scene, handle;
  kumihimo::Signal<bool> scrollbar_hovered, scrollbar_focused;
  kumihimo::Signal<float> sidebar;
  kumihimo::Signal<bool> rendering_open, background_section_open, shadows_open, lighting_open,
      frame_open, draws_open, uploads_open, session_open;
  kumihimo::Signal<std::string> msaa;
  kumihimo::Signal<kumihimo::HsvColor> background;
  kumihimo::Signal<bool> background_open, checkerboard;
  kumihimo::Signal<kumihimo::HsvColor> alternate;
  kumihimo::Signal<bool> alternate_open;
  kumihimo::Signal<float> checker_size;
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
  // Morphs: the meshes with resident weights, the key of the row chosen,
  // that mesh's weights and the key of the one the Slider holds.
  kumihimo::Signal<bool> morphs_open;
  kumihimo::Signal<std::vector<ui::ViewRecord>> morph_meshes;
  kumihimo::Signal<bool> morph_selected;
  kumihimo::Signal<std::string> morph_status;
  kumihimo::Signal<std::string> morph_mesh, morph_slot;
  kumihimo::Signal<float> morph_weight;
  kumihimo::Signal<std::string> morph_weight_label;
  kumihimo::Signal<std::vector<ui::ViewRecord>> morph_rows;
  kumihimo::Signal<bool> morph_overridden, morphs_overridden;
  // Materials: the resident materials, the key of the row chosen, that
  // material's description, and its MToon values with their drafts in table order.
  kumihimo::Signal<bool> materials_open;
  kumihimo::Signal<std::vector<ui::ViewRecord>> material_list;
  kumihimo::Signal<std::string> material;
  kumihimo::Signal<bool> material_selected, material_editable;
  kumihimo::Signal<std::string> material_status;
  kumihimo::Signal<std::vector<std::string>> material_lines;
  kumihimo::Signal<std::vector<ui::ViewRecord>> material_rows, material_textures;
  kumihimo::Signal<std::string> material_texture;
  kumihimo::Signal<bool> material_overridden, materials_overridden, morph_none, material_none;
  // Skeleton: whether bones and labels are drawn, the skeletons, the path of
  // the row chosen, its joints and the key of the one highlighted.
  kumihimo::Signal<bool> skeleton_open, show_skeleton, joint_labels;
  // Timing: the CPU, GPU and Latency summaries.
  kumihimo::Signal<bool> timing_open;
  kumihimo::Signal<std::vector<ui::ViewRecord>> cpu_timing, gpu_timing, latency_timing;
  kumihimo::Signal<bool> gpu_timestamps;
  kumihimo::Signal<std::vector<ui::ViewRecord>> skeleton_list;
  kumihimo::Signal<std::string> skeleton;
  kumihimo::Signal<bool> skeleton_none, skeleton_selected;
  kumihimo::Signal<std::string> skeleton_status, skeleton_error;
  kumihimo::Signal<std::vector<ui::ViewRecord>> joint_rows;
  kumihimo::Signal<std::string> joint;
  // The live avatar: whether there is one, its transport and status, and the
  // runtime's identity, counts, mismatches and diagnostics.
  kumihimo::Signal<bool> avatar_live, avatar_open, avatar_runtime_open;
  kumihimo::Signal<std::string> avatar_play_label, avatar_error;
  kumihimo::Signal<std::vector<ui::ViewRecord>> avatar_rows, avatar_runtime_rows, avatar_notes;
  // The weight Slider's range.
  kumihimo::Signal<float> morph_min, morph_max;
  // What the MMD physics changed or left inert to admit the model.
  kumihimo::Signal<bool> avatar_physics, avatar_admission_open;
  kumihimo::Signal<std::string> avatar_admission;
  kumihimo::Signal<std::vector<ui::ViewRecord>> avatar_admission_notes;
  kumihimo::Signal<bool> avatar_noted, avatar_admitted;
  std::vector<kumihimo::Signal<float>> material_values;
  std::vector<kumihimo::Signal<kumihimo::TextEditState>> material_drafts;
};

Panel::Panel(std::uint32_t samples, std::filesystem::path views, Sections sections)
    : theme_(kumihimo::dark_theme()),
      profiler_(std::make_unique<kumihimo::FrameProfiler>(
          Require(kumihimo::FrameProfiler::create({.history_capacity = 4096}), "profiler rejected"))) {
  // The views style everything they show (theme.kumihimo), and the widgets
  // they compose read the theme's tokens, so the host gives no sheet.
  runtime_ = std::make_unique<ui::Runtime>(ui::RuntimeOptions{
      .viewport = {640, 360}, .text = &text_, .theme = &theme_, .profiler = profiler_.get()});
  for (const auto& [name, font] : Text::fonts()) runtime_->font(name, font);
  names_ = std::make_unique<Names>(*runtime_, samples, sections);
  const auto command = [&](const char* id, const char* label, std::function<void(ui::Change&)> run) {
    (void)Require(runtime_->command(ui::Command(id, label).run(std::move(run))),
        "workspace command rejected");
  };
  const auto request = [this](PanelAction action) {
    return [this, action](ui::Change&) { requested_.push_back(action); };
  };
  command("toon.switch_path", "Switch path", request(PanelAction::SwitchPath));
  command("toon.open_file", "Open file", request(PanelAction::OpenFile));
  command("toon.reset_camera", "Reset camera", request(PanelAction::ResetCamera));
  command("toon.zoom_in", "Zoom in", request(PanelAction::ZoomIn));
  command("toon.zoom_out", "Zoom out", request(PanelAction::ZoomOut));
  command("toon.play", "Play or pause", request(PanelAction::TogglePlayback));
  command("toon.seek_start", "Go to start", request(PanelAction::SeekStart));
  command("toon.step_back", "Step back", request(PanelAction::StepBack));
  command("toon.step_forward", "Step forward", request(PanelAction::StepForward));
  command("toon.avatar_play", "Play or pause the avatar", request(PanelAction::ToggleAvatar));
  command("toon.avatar_reset", "Reset the avatar", request(PanelAction::ResetAvatar));
  command("toon.avatar_stop", "Stop the avatar", request(PanelAction::StopAvatar));
  // Morphs and materials: release the shown override, or all of them.
  (void)Require(runtime_->command(ui::Command("toon.morph_release", "Release morph override")
                    .enabled(names_->morph_overridden)
                    .run([this](ui::Change&) {
                      if (morph_mesh_) edits_.morphs.push_back({*morph_mesh_, std::nullopt});
                    })),
      "workspace command rejected");
  (void)Require(runtime_->command(ui::Command("toon.material_release", "Release material override")
                    .enabled(names_->material_overridden)
                    .run([this](ui::Change&) {
                      if (material_) edits_.materials.push_back({*material_, std::nullopt});
                    })),
      "workspace command rejected");
  (void)Require(runtime_->command(ui::Command("toon.material_release_all", "Release all material overrides")
                    .enabled(names_->materials_overridden)
                    .run([this](ui::Change&) {
                      for (const auto material : material_overridden_)
                        edits_.materials.push_back({material, std::nullopt});
                    })),
      "workspace command rejected");
  (void)Require(runtime_->command(ui::Command("toon.morph_release_all", "Release all morph overrides")
                    .enabled(names_->morphs_overridden)
                    .run([this](ui::Change&) {
                      for (const auto mesh : morph_overridden_) edits_.morphs.push_back({mesh, std::nullopt});
                    })),
      "workspace command rejected");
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

  // Measurements change every frame, and each change composes the workspace
  // again, so the host says when to show them; input shows them at once.
  const bool refresh = std::exchange(touched_, false) || state.refresh;
  const float handle = std::min(8.0F, viewport.width * 0.05F);
  const float available = std::max(0.0F, viewport.width - handle);
  Take(runtime_->update([&](ui::Change& change) {
    const auto& n = *names_;
    change.set(n.scene, state.scene);
    change.set(n.open_error, state.open_error);
    change.set(n.capture, state.capture);
    change.set(n.device, state.device);
    change.set(n.mode, Format("%u x %u  %ux MSAA", state.width, state.height, state.samples));
    change.set(n.path, std::string(state.handoff ? "GPU handoff" : "CPU readback"));
    std::vector<ui::ViewRecord> tiles;
    for (std::size_t view = 0; view < state.shadow_tiles.size(); ++view) {
      const auto& shown = state.shadow_tiles[view];
      tiles.push_back({{"key", std::to_string(view)},
          {"label", Format("View %zu, %s", view + 1,
                        shown.light == 0 ? "camera key"
                        : shown.perspective ? "spot light" : "directional light")}});
    }
    change.set(n.shadow_tiles, std::move(tiles));
    change.set(n.shadow_note, std::string(!state.handoff && state.shadow_views > 0
        ? "The views' images need the GPU handoff" : ""));
    change.set(n.gpu_timestamps, state.gpu_timing);
    if (state.timing_revision != timing_revision_) {
      timing_revision_ = state.timing_revision;
      change.set(n.cpu_timing, TimingRecords(state.cpu_timing));
      change.set(n.gpu_timing, TimingRecords(state.gpu_timing_rows));
      change.set(n.latency_timing, TimingRecords(state.latency_timing));
    }
    // The time code Slider is continuous: it shows the exact time over a
    // range of up to its 1000000 whole-code stops, ending between them or not.
    const double codes = state.end - state.start;
    const bool whole = state.animated && codes > 0 && codes <= 1000000;
    change.set(n.animated, state.animated);
    change.set(n.time_slider, whole);
    change.set(n.play_label, std::string(state.playing ? "Pause" : "Play"));
    change.set(n.time_start, static_cast<float>(whole ? state.start : 0.0));
    change.set(n.time_end, static_cast<float>(whole ? state.end : 1.0));
    change.set(n.time, static_cast<float>(whole ? std::clamp(state.time, state.start, state.end) : 0.0));
    change.set(n.time_line, Format("%.3f of %g to %g, %g codes/s", state.time, state.start,
        state.end, state.codes_per_second));
    change.set(n.syncs, Format("Hydra syncs: %llu", static_cast<unsigned long long>(state.hydra_syncs)));
    if (refresh) MeasurementRecords(state, mean, p99, change);
    AvatarRecords(state.avatar, refresh, change);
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

void Panel::MeasurementRecords(const PanelState& state, double mean, double p99, ui::Change& change) {
  const auto& n = *names_;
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
      Stat("parts", "Mesh parts", std::to_string(state.counts.draws)),
      Stat("mtoon", "MToon parts", std::to_string(state.counts.mtoon)),
      Stat("mmd", "MMD parts", Format("%zu, %zu with an edge", state.counts.mmd, state.counts.mmd_outline)),
      Stat("skinned", "Skinned parts", std::to_string(state.counts.skinned)),
      Stat("materials", "Materials", Format("%zu MToon, %zu MMD, %zu preview", state.counts.mtoon_materials,
                                         state.counts.mmd_materials, state.counts.preview_materials)),
      Stat("textures", "Textures", std::to_string(state.counts.textures)),
      Stat("lights", "Scene lights", std::to_string(state.lights)),
      Stat("calls", "Draw calls", std::to_string(state.draws.unlit + state.draws.outline +
                                                 state.draws.opaque + state.draws.transparent)),
      Stat("unlit", "Unlit draws", std::to_string(state.draws.unlit)),
      Stat("outline", "Outline draws", std::to_string(state.draws.outline)),
      Stat("opaque", "Opaque draws", std::to_string(state.draws.opaque)),
      Stat("transparent", "Transparent draws", std::to_string(state.draws.transparent)),
      Stat("triangles", "Triangles", std::to_string(state.draws.triangles)),
      Stat("binds", "Pipeline binds", std::to_string(state.draws.pipeline_binds)),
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
      Stat("swapchains", "Swapchain recreates", std::to_string(state.swapchain_recreates)),
      Stat("sample-changes", "Sample changes", std::to_string(state.sample_changes)),
      Stat("release-waits", "Release waits", std::to_string(state.release_waits)),
      Stat("validation", "Validation", Format("%s, %u message(s)", state.validation ? "on" : "off",
                                           state.validation_messages))});
  ui::PlotSeries interval{"interval", "Host frame", {}, {0.45F, 0.7F, 1.0F, 1.0F}};
  for (const double value : intervals_) interval.values.emplace_back(value);
  change.set(n.frame_series, std::vector<ui::PlotSeries>{std::move(interval)});
  // A closed section shows nothing, and opening one is input.
  if (n.morphs_open.read()) MorphRecords(state.scene_values, change);
  if (n.materials_open.read()) MaterialRecords(state.scene_values, change);
  SkeletonRecords(state.skeletons, change);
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
  const float weight = names_->morph_weight.read();
  Take(runtime_->dispatch(event, source), "workspace input failed");
  // Only input moves the Slider between the host's updates.
  if (names_->time.read() != shown) requested_.push_back(PanelAction::Seek);
  // The weight Slider moved: override the mesh's weights with that one
  // changed, as the native overlay's drag does. A row chosen since the last
  // Update is not shown yet, so nothing edits it.
  if (morph_mesh_ && names_->morph_weight.read() != weight &&
      names_->morph_mesh.read() == std::to_string(*morph_mesh_) &&
      names_->morph_slot.read() == std::to_string(morph_slot_) && morph_slot_ < morph_weights_.size()) {
    morph_weights_[morph_slot_] = names_->morph_weight.read();
    edits_.morphs.push_back({*morph_mesh_, morph_weights_});
  }
  // A committed MToon value: override the material with the values shown.
  if (material_ && material_editable_ && !material_shown_.empty() &&
      names_->material.read() == std::to_string(*material_) &&
      names_->material_texture.read() == kMaterialTextures[material_texture_].key) {
    std::vector<float> values;
    values.reserve(names_->material_values.size());
    for (const auto& value : names_->material_values) values.push_back(value.read());
    if (values != material_shown_ &&
        std::all_of(values.begin(), values.end(), [](float x) { return std::isfinite(x); })) {
      material_shown_ = values;
      material_base_ = WithFloats(material_base_, material_texture_, values);
      edits_.materials.push_back({*material_, material_base_});
    }
  }
  // A pointer passing over is no reason to show measurements early; a drag
  // that edits is.
  if (!std::holds_alternative<kumihimo::PointerMove>(event.data) || !requested_.empty() ||
      !edits_.morphs.empty() || !edits_.materials.empty())
    touched_ = true;
  Settle();
  return std::exchange(requested_, {});
}

RenderSettings Panel::settings() const {
  const auto& n = *names_;
  RenderSettings settings;
  settings.samples = Samples(n.msaa.read());
  settings.background.checkerboard = n.checkerboard.read();
  settings.background.color = Linear(n.background.read());
  settings.background.alternate = Linear(n.alternate.read());
  settings.background.checker_size = static_cast<std::uint32_t>(std::clamp(n.checker_size.read(), 1.0F, 128.0F));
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

void Panel::SetSamples(std::uint32_t samples) {
  Take(runtime_->update([&](ui::Change& change) { change.set(names_->msaa, SamplesKey(samples)); }),
      "workspace samples rejected");
}

void Panel::SetHidden(bool hidden) {
  if (hidden == names_->ui_hidden.read()) return;
  touched_ = true;
  if (hidden) {
    hidden_scroll_ = inspector_scroll();
    // Nothing held or hovered outlives the controls.
    (void)Dispatch({time_, kumihimo::PointerCancel{{1}}});
  }
  Take(runtime_->update([&](ui::Change& change) {
    change.set(names_->ui_hidden, hidden);
    if (!hidden) change.scroll("inspector", {0, hidden_scroll_});
  }), "workspace visibility rejected");
  Settle();
}

bool Panel::hidden() const {
  return names_->ui_hidden.read();
}

double Panel::seek_time() const {
  return names_->time.read();
}

void Panel::MaterialRecords(const Toon::FrameSnapshot* scene, ui::Change& change) {
  const auto& n = *names_;
  const std::string key = n.material.read();
  std::vector<ui::ViewRecord> list;
  material_overridden_.clear();
  const Toon::MaterialSnapshot* chosen = nullptr;
  if (scene != nullptr) {
    for (const auto& material : scene->materials) {
      if (material.parameters_overridden) material_overridden_.push_back(material.id);
      auto id = std::to_string(material.id);
      if (id == key) chosen = &material;
      list.push_back({{"key", std::move(id)}, {"model", std::string(ModelName(material.material.model))},
          {"state", std::string(material.parameters_overridden ? "override" : "scene")}});
    }
  }
  // A material the scene no longer has leaves the section; a newly chosen
  // one is shown with fresh drafts.
  if (chosen == nullptr) {
    material_.reset();
    change.set(n.material, std::string());
  } else if (material_ != chosen->id) {
    material_ = chosen->id;
    material_shown_.clear();
  }
  change.set(n.material_none, list.empty());
  change.set(n.material_list, std::move(list));
  change.set(n.materials_overridden, !material_overridden_.empty());
  change.set(n.material_selected, chosen != nullptr);
  if (chosen == nullptr) {
    material_editable_ = false;
    material_shown_.clear();
    change.set(n.material_overridden, false);
    change.set(n.material_editable, false);
    return;
  }
  const auto& values = chosen->material;
  change.set(n.material_status, Format("Material %u: %s", chosen->id,
      chosen->parameters_overridden ? "override active" : "following the scene"));
  change.set(n.material_overridden, chosen->parameters_overridden);
  // What the native overlay writes above the values.
  std::vector<std::string> lines;
  const auto mode = values.alpha_mode;
  lines.push_back(Format("Alpha mode: %s; double sided: %s",
      mode == Toon::ToonAlphaMode::Opaque ? "opaque" : mode == Toon::ToonAlphaMode::Mask ? "mask" : "blend",
      values.double_sided ? "yes" : "no"));
  for (const auto& mesh : scene->meshes) {
    if (mesh.material == chosen->id)
      lines.push_back(Format("Bound mesh %u", mesh.id));
    else if (mesh.parts && std::any_of(mesh.parts->begin(), mesh.parts->end(),
                 [&](const Toon::MeshPart& part) { return part.material == chosen->id; }))
      lines.push_back(Format("Bound mesh %u (face subset)", mesh.id));
  }
  if (values.model == Toon::ToonShadingModel::PreviewSurface) {
    lines.push_back(values.preview.enabled
        ? Format("Metallic: %.3f; roughness: %.3f", static_cast<double>(values.preview.metallic),
              static_cast<double>(values.preview.roughness))
        : std::string("Unreadable material: using mesh display colour."));
  }
  if (values.model == Toon::ToonShadingModel::MToon) {
    const auto width = values.mtoon.outline_width_mode;
    lines.push_back(Format("Outline: %s; width mode: %s", Toon::HasOutline(values) ? "on" : "off",
        width == Toon::ToonOutlineWidthMode::World ? "world"
        : width == Toon::ToonOutlineWidthMode::Screen ? "screen" : "none"));
    lines.push_back(Format("Render queue: %d; depth writes: %s", Toon::RenderQueue(values),
        Toon::WritesDepth(values) ? "on" : "off"));
  }
  change.set(n.material_lines, std::move(lines));
  material_editable_ = values.model == Toon::ToonShadingModel::MToon;
  change.set(n.material_editable, material_editable_);
  if (!material_editable_) {
    material_shown_.clear();
    change.set(n.material_rows, MaterialRows(values));
    return;
  }
  // MToon: a value the scene changed, or every value of a newly shown
  // material or texture, is set with a fresh draft; a value it kept keeps its
  // draft.
  material_base_ = values;
  std::vector<ui::ViewRecord> textures;
  const std::string texture_key = n.material_texture.read();
  std::size_t texture = 0;
  for (std::size_t i = 0; i < std::size(kMaterialTextures); ++i) {
    const auto& entry = kMaterialTextures[i];
    if (texture_key == entry.key) texture = i;
    textures.push_back({{"key", std::string(entry.key)}, {"name", std::string(entry.label)},
        {"texture", TextureName(*entry.ref(material_base_))}});
  }
  change.set(n.material_textures, std::move(textures));
  const bool other_texture = std::exchange(material_texture_, texture) != texture;
  const auto scene_values = MaterialFloats(values, texture);
  const bool fresh = material_shown_.size() != scene_values.size();
  for (std::size_t i = 0; i < scene_values.size(); ++i) {
    const bool transform = i >= scene_values.size() - kTransformValues;
    if (!fresh && !(transform && other_texture) && scene_values[i] == material_shown_[i]) continue;
    change.set(n.material_values[i], scene_values[i]);
    change.set(n.material_drafts[i], Require(runtime_->text_edit_state(
        Format("%.3f", static_cast<double>(scene_values[i]))), "material draft rejected"));
  }
  material_shown_ = scene_values;
}

void Panel::AvatarRecords(const Toon::viewport::AvatarRuntimeStatus* avatar, bool refresh, ui::Change& change) {
  const auto& n = *names_;
  change.set(n.avatar_live, avatar != nullptr);
  if (avatar == nullptr) return;
  const auto& a = *avatar;
  const auto number = [](auto value) { return std::to_string(value); };
  change.set(n.avatar_play_label, std::string(a.playing ? "Pause" : "Play"));
  change.set(n.avatar_error, a.error);
  if (!refresh) return;
  std::vector<ui::ViewRecord> rows{
      Stat("state", "State", a.stopped ? "Stopped" : a.playing ? "Playing" : "Paused"),
      Stat("tick", "Tick", number(a.physics_steps)),
      Stat("time", "Time", Format("%.3f s", a.evaluation_seconds)),
  };
  // `physics` marks every session with ticks; the VRM one says so itself.
  // Each reports what it has: MMD's physics no clip range or backlog.
  const bool mmd = a.physics && !a.vrm_session;
  if (mmd) {
    rows.push_back(Stat("bodies", "Bodies", number(a.bodies)));
  } else {
    rows.push_back(Stat("clip", "Clip", Format("%.3f to %.3f s", a.clip_start, a.clip_end)));
    rows.push_back(Stat("springs", "Springs", a.secondary_motion ? "on" : "off"));
    rows.push_back(Stat("backlog", "Backlog", Format("%.3f s", a.pending_seconds)));
  }
  change.set(n.avatar_rows, std::move(rows));
  std::vector<ui::ViewRecord> runtime{
      Stat("avatar", "Avatar", a.avatar),
      Stat("instance", "Instance", Format("%llu, generation %llu", static_cast<unsigned long long>(a.instance),
                                        static_cast<unsigned long long>(a.generation))),
      Stat("frame", "Frame", number(a.frame)),
      Stat("layout", "Layout", Format("version %llu, epoch %llu", static_cast<unsigned long long>(a.layout_version),
                                    static_cast<unsigned long long>(a.binding_epoch))),
      Stat("published", "Published", number(a.published)),
      Stat("refused", "Refused", number(a.refused)),
      Stat("resets", "Resets", number(a.resets)),
      Stat("extracted", "Extracted", number(a.extracted)),
      Stat("late", "Late reads", number(a.late + a.held)),
      Stat("joints", "Joints", number(a.joints)),
      Stat("shapes", "Shapes", number(a.shapes)),
      Stat("inputs", "Material inputs", number(a.material_inputs)),
      Stat("skins", "Bound skins", number(a.skins)),
      Stat("morphs", "Bound morphs", number(a.morphs)),
      Stat("materials", "Bound materials", number(a.materials)),
      Stat("mismatches", "Mismatches", number(a.mismatches.size()))};
  if (mmd) runtime.push_back(Stat("uvs", "Bound UV meshes", number(a.uvs)));
  if (!a.look_at.empty()) {
    runtime.push_back(Stat("look-at", "LookAt", a.look_at));
    runtime.push_back(Stat("expressions", "Expressions", number(a.expressions)));
  }
  change.set(n.avatar_runtime_rows, std::move(runtime));
  // Keyed by position: two entries may read the same. Built only while their
  // section is open and when they differ, as a model can have hundreds.
  std::vector<ui::ViewRecord> notes;
  const auto note = [&](std::string text) {
    notes.push_back(Stat("note-" + std::to_string(notes.size()), "", std::move(text)));
  };
  if (n.avatar_runtime_open.read() &&
      (shown_mismatches_ != a.mismatches || shown_diagnostics_ != a.diagnostics)) {
    shown_mismatches_ = a.mismatches;
    shown_diagnostics_ = a.diagnostics;
    for (const auto& [subject, reason] : a.mismatches) note(subject + ": " + reason);
    for (const auto& [code, count] : a.diagnostics) note(code + " (" + std::to_string(count) + ")");
    change.set(n.avatar_noted, !notes.empty());
    change.set(n.avatar_notes, std::exchange(notes, {}));
  }
  change.set(n.avatar_physics, mmd);
  if (!mmd || !n.avatar_admission_open.read()) return;
  change.set(n.avatar_admission, "Normalized damping: " + number(a.damping_normalizations.size()) +
                                     "; inert joints: " + number(a.inert_joints.size()));
  for (const auto& record : a.damping_normalizations)
    note(record.attribute + ": " + Format("%.9g to %.9g", record.original, record.coefficient));
  for (const auto& path : a.inert_joints) note("Inert joint: " + path);
  change.set(n.avatar_admitted, !notes.empty());
  change.set(n.avatar_admission_notes, std::move(notes));
}

void Panel::SkeletonRecords(const std::vector<Toon::viewport::SkeletonDebug>* skeletons,
    ui::Change& change) {
  const auto& n = *names_;
  // Unread while the section is closed and no bones are drawn: the section
  // keeps what it last showed.
  if (skeletons == nullptr) return;
  std::vector<ui::ViewRecord> list;
  const std::string path = n.skeleton.read();
  const Toon::viewport::SkeletonDebug* chosen = nullptr;
  for (const auto& skeleton : *skeletons) {
    if (skeleton.path == path) chosen = &skeleton;
    list.push_back({{"path", skeleton.path}, {"joints", std::to_string(skeleton.joints.size())}});
  }
  // No joint is highlighted until a row of the chosen skeleton is.
  if (chosen == nullptr) {
    skeleton_.reset();
    change.set(n.skeleton, std::string());
    change.set(n.joint, std::string());
  } else if (skeleton_ != chosen->path) {
    skeleton_ = chosen->path;
    change.set(n.joint, std::string());
  }
  change.set(n.skeleton_none, list.empty());
  change.set(n.skeleton_list, std::move(list));
  change.set(n.skeleton_selected, chosen != nullptr);
  joint_names_.clear();
  if (chosen == nullptr) return;
  change.set(n.skeleton_status, chosen->path + ": " + std::to_string(chosen->joints.size()) + " joints");
  change.set(n.skeleton_error, chosen->error);
  std::vector<ui::ViewRecord> rows;
  rows.reserve(chosen->joints.size());
  for (std::size_t index = 0; index < chosen->joints.size(); ++index) {
    const auto& joint = chosen->joints[index];
    const bool parented = joint.parent >= 0 && static_cast<std::size_t>(joint.parent) < chosen->joints.size();
    rows.push_back({{"key", std::to_string(index)}, {"joint", Leaf(joint.name)},
        {"parent", parented ? Leaf(chosen->joints[static_cast<std::size_t>(joint.parent)].name) : std::string("root")},
        {"world", Format("%.2f %.2f %.2f", static_cast<double>(joint.world.x),
                      static_cast<double>(joint.world.y), static_cast<double>(joint.world.z))}});
    joint_names_.push_back(joint.name);
  }
  change.set(n.joint_rows, std::move(rows));
}

bool Panel::wants_skeletons() const {
  return names_->skeleton_open.read() || names_->show_skeleton.read();
}

SkeletonView Panel::skeleton_view() const {
  const auto& n = *names_;
  SkeletonView view{n.show_skeleton.read() && !hidden(), n.joint_labels.read(), {}, {}};
  const std::string joint = n.joint.read();
  if (!skeleton_ || n.skeleton.read() != *skeleton_) return view;
  for (std::size_t index = 0; index < joint_names_.size(); ++index) {
    if (joint != std::to_string(index)) continue;
    view.skeleton = *skeleton_;
    view.joint = joint_names_[index];
  }
  return view;
}

std::optional<kumihimo::DrawGlyphRun> Panel::Label(
    std::string_view text, kumihimo::Point origin, kumihimo::Color color) {
  auto run = text_.shape(text, {.font = kUiFont, .size = 12});
  if (!run) return std::nullopt;
  return kumihimo::DrawGlyphRun{origin, std::move(*run.value), color};
}

SceneEdits Panel::TakeEdits() {
  return std::exchange(edits_, {});
}

void Panel::MorphRecords(const Toon::FrameSnapshot* scene, ui::Change& change) {
  const auto& n = *names_;
  const std::string key = n.morph_mesh.read();
  std::vector<ui::ViewRecord> meshes;
  morph_overridden_.clear();
  const Toon::MeshSnapshot* chosen = nullptr;
  if (scene != nullptr) {
    for (const auto& mesh : scene->meshes) {
      if (!mesh.morph_offsets || mesh.morph_offsets->empty() || !mesh.morph_weights ||
          mesh.morph_weights->empty())
        continue;
      if (mesh.morph_weights_overridden) morph_overridden_.push_back(mesh.id);
      auto id = std::to_string(mesh.id);
      if (id == key) chosen = &mesh;
      meshes.push_back({{"key", std::move(id)}, {"weights", std::to_string(mesh.morph_weights->size())},
          {"state", std::string(mesh.morph_weights_overridden ? "override" : "scene")}});
    }
  }
  // A mesh the scene no longer has leaves the section; a newly chosen one
  // starts at its first weight.
  const bool fresh = chosen != nullptr && morph_mesh_ != chosen->id;
  if (chosen == nullptr) {
    morph_mesh_.reset();
    change.set(n.morph_mesh, std::string());
  } else {
    morph_mesh_ = chosen->id;
  }
  change.set(n.morph_none, meshes.empty());
  change.set(n.morph_meshes, std::move(meshes));
  change.set(n.morphs_overridden, !morph_overridden_.empty());
  change.set(n.morph_selected, chosen != nullptr);
  if (chosen == nullptr) {
    morph_weights_.clear();
    change.set(n.morph_overridden, false);
    return;
  }
  morph_weights_ = *chosen->morph_weights;
  const auto count = morph_weights_.size();
  const std::string slot = n.morph_slot.read();
  morph_slot_ = 0;
  for (std::size_t index = 0; !fresh && index < count; ++index) {
    if (slot == std::to_string(index)) morph_slot_ = index;
  }
  change.set(n.morph_status, Format("Mesh %u: %s", chosen->id,
      chosen->morph_weights_overridden ? "override active" : "following the scene"));
  change.set(n.morph_overridden, chosen->morph_weights_overridden);
  change.set(n.morph_slot, std::to_string(morph_slot_));
  // Weights go beyond 0 to 1 in some motions, and a Slider refuses a value
  // outside its range.
  const float weight = morph_weights_[morph_slot_];
  change.set(n.morph_min, std::min(0.0F, weight));
  change.set(n.morph_max, std::max(1.0F, weight));
  change.set(n.morph_weight, weight);
  change.set(n.morph_weight_label, Format("Weight %zu", morph_slot_));
  std::vector<ui::ViewRecord> rows;
  rows.reserve(count);
  for (std::size_t index = 0; index < count; ++index)
    rows.push_back({{"key", std::to_string(index)}, {"name", Format("Weight %zu", index)},
        {"value", Format("%.3f", static_cast<double>(morph_weights_[index]))}});
  change.set(n.morph_rows, std::move(rows));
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

bool Panel::wants_shadow_previews() const {
  return names_->shadows_open.read() && !hidden();
}

std::string Panel::ShadowSlot(std::size_t view) {
  return "shadow-view-" + std::to_string(view);
}

void Panel::BindTextures(std::vector<kumihimo::ExternalTexture> textures) {
  Take(runtime_->bind_external_textures(std::move(textures)), "texture bindings rejected");
}

const kumihimo::UiDrawList& Panel::paint() const {
  return runtime_->frame();
}

bool Panel::editing() const {
  return runtime_->editing();
}

void Panel::Profile(bool on) {
  profiler_->clear();
  profiler_->enable(on);
}

kumihimo::ProfilingSnapshot Panel::profile() const {
  return profiler_->snapshot();
}

kumihimo::GlyphAtlasFrame Panel::Prepare(float scale, kumihimo::ImageHandle first) {
  // Every section open over a large live model writes more than the default
  // 4,096 characters, clipped ones included; exceeding the limit is an error.
  kumihimo::GlyphAtlasLimits limits;
  limits.glyphs = 65536;
  return Require(text_.Prepare(paint(), scale, first, limits), "workspace glyph atlas rejected");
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
  return !hidden() && Contains(bounds("workspace-handle"), position);
}

float Panel::sidebar_size() const {
  return runtime_->split("workspace").value_or(names_->sidebar.read());
}

float Panel::inspector_scroll() const {
  const auto box = runtime_->scroll("inspector");
  return box ? box->geometry.offset.y : 0.0F;
}

} // namespace toon_kumihimo
