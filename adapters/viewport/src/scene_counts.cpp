// SPDX-License-Identifier: Apache-2.0
#include "scene_counts.hpp"

#include <toon/extraction.hpp>

#include <algorithm>

namespace Toon::viewport {

// What the last frame drew, as the Hydra host evidence counts it: which
// model each material selected, and how many draws selected MToon, blended,
// added a hull, selected MMD, were skinned and drew authored normals.
SceneCounts CountScene(const DrawList& draws) {
  SceneCounts counts;
  counts.textures = draws.textures.size();
  for (const MaterialSnapshot& material : draws.materials) {
    if (material.material.model == ToonShadingModel::PreviewSurface) {
      ++counts.preview_materials;
    } else if (material.material.model == ToonShadingModel::MToon) {
      ++counts.mtoon_materials;
    } else {
      ++counts.mmd_materials;
    }
  }
  // A draw is one part of a mesh its face subsets divide it into.
  for (const MeshSnapshot& mesh : draws.draws) {
    if (mesh.parts == nullptr) {
      continue;
    }
    const std::size_t parts = mesh.parts->size();
    counts.draws += parts;
    counts.skinned += IsSkinned(mesh) ? parts : 0U;
    counts.authored_normals += mesh.authored_normals ? parts : 0U;
    for (const MeshPart& part : *mesh.parts) {
      const auto material = std::lower_bound(draws.materials.begin(),
          draws.materials.end(), part.material,
          [](const MaterialSnapshot& entry, MaterialId id) {
            return entry.id < id;
          });
      if (material != draws.materials.end() && material->id == part.material &&
          material->material.model == ToonShadingModel::MMD) {
        ++counts.mmd;
        counts.mmd_outline +=
            draws.outlines && HasOutline(material->material) ? 1U : 0U;
      } else if (material != draws.materials.end() && material->id == part.material &&
          material->material.model == ToonShadingModel::MToon) {
        ++counts.mtoon;
        counts.transparent += IsTransparent(material->material) ? 1U : 0U;
        counts.outline += draws.outlines && HasOutline(material->material) ? 1U : 0U;
      }
    }
  }
  return counts;
}

} // namespace Toon::viewport
