// SPDX-License-Identifier: Apache-2.0
// The compositor's checkerboard on its own (composite.slang), for a host that
// blends the premultiplied product over a background it draws itself.
struct CheckerboardConstants {
  float4 color; // w: cell size in framebuffer pixels
  float4 alternate;
  float2 origin; // the scene's top-left corner, where the first cell starts
};
[[vk::push_constant]] ConstantBuffer<CheckerboardConstants> checkerboard;

[shader("vertex")]
float4 vertex_main(uint vertex : SV_VulkanVertexID) : SV_Position {
  return float4(vertex == 1 ? 3.0 : -1.0, vertex == 2 ? 3.0 : -1.0, 0, 1);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target {
  const uint2 cell = uint2((position.xy - checkerboard.origin) / checkerboard.color.w);
  const bool alternate = ((cell.x + cell.y) & 1) != 0;
  // The sRGB attachment encodes this.
  return float4(alternate ? checkerboard.alternate.rgb : checkerboard.color.rgb, 1);
}
