// SPDX-License-Identifier: Apache-2.0
// One tile of the handed-off shadow previews (GPU handoff policy §13): a
// shared shadow view's stored depth as a linear grey, opaque. Vulkan only.

// Must match vulkan_internal::PreviewConstants.
struct PreviewConstants {
  // The tile's top-left corner and side in the preview's pixels.
  float2 origin;
  float tile;
  // The shadow map's texels on a side.
  float resolution;
};
[[vk::push_constant]] ConstantBuffer<PreviewConstants> preview;
[[vk::binding(0, 0)]] Sampler2D<float4> shadow;

[shader("vertex")]
float4 vertex_main(uint vertex : SV_VulkanVertexID) : SV_Position {
  return float4(vertex == 1 ? 3.0 : -1.0, vertex == 2 ? 3.0 : -1.0, 0, 1);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target {
  // The view's up is at the map's bottom row and the tile's top row.
  float2 at = position.xy - preview.origin;
  at.y = preview.tile - at.y;
  const int2 texel = int2(at * (preview.resolution / preview.tile));
  return float4(shadow.Load(int3(texel, 0)).rrr, 1);
}
