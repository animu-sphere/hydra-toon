// SPDX-License-Identifier: Apache-2.0
// What a frame's draw list holds, by shading model, for the hosts' Draws
// sections and the viewport's scene summary.
#pragma once

#include <cstddef>

namespace Toon {
struct DrawList;
}

namespace Toon::viewport {

// What the last frame drew, as the Hydra host evidence counts it.
struct SceneCounts {
  std::size_t draws = 0;
  std::size_t mtoon = 0;
  std::size_t transparent = 0;
  std::size_t outline = 0;
  std::size_t mmd = 0;
  std::size_t mmd_outline = 0;
  std::size_t skinned = 0;
  std::size_t authored_normals = 0;
  std::size_t preview_materials = 0;
  std::size_t mtoon_materials = 0;
  std::size_t mmd_materials = 0;
  std::size_t textures = 0;
};

[[nodiscard]] SceneCounts CountScene(const DrawList& draws);

} // namespace Toon::viewport
