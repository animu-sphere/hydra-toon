// SPDX-License-Identifier: Apache-2.0
#include "checkerboard.hpp"

#include <stdexcept>
#include <string>

namespace toon_kumihimo {
namespace {

// CheckerboardConstants of shaders/present/checkerboard.slang.
struct Constants {
  float color[4];
  float alternate[4];
  float origin[2];
};

bool Failed(VkResult result) {
  return result != VK_SUCCESS;
}

VkShaderModule Module(VkDevice device, const std::vector<std::uint32_t>& words) {
  VkShaderModuleCreateInfo create{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  create.codeSize = words.size() * sizeof(std::uint32_t);
  create.pCode = words.data();
  VkShaderModule module = VK_NULL_HANDLE;
  return Failed(vkCreateShaderModule(device, &create, nullptr, &module)) ? VK_NULL_HANDLE : module;
}

} // namespace

Checkerboard::Checkerboard(VkDevice device, VkRenderPass pass,
    const std::vector<std::uint32_t>& vertex, const std::vector<std::uint32_t>& fragment)
    : device_(device) {
  const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants)};
  VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout.pushConstantRangeCount = 1;
  layout.pPushConstantRanges = &range;
  if (Failed(vkCreatePipelineLayout(device_, &layout, nullptr, &layout_)))
    throw std::runtime_error("vkCreatePipelineLayout(checkerboard) failed");

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[0].module = Module(device_, vertex);
  stages[1].module = Module(device_, fragment);
  stages[0].pName = stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport{
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1.0F;
  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState attachment{};
  attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &attachment;
  const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = states;
  VkGraphicsPipelineCreateInfo create{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  create.stageCount = 2;
  create.pStages = stages;
  create.pVertexInputState = &input;
  create.pInputAssemblyState = &assembly;
  create.pViewportState = &viewport;
  create.pRasterizationState = &raster;
  create.pMultisampleState = &multisample;
  create.pColorBlendState = &blend;
  create.pDynamicState = &dynamic;
  create.layout = layout_;
  create.renderPass = pass;
  const bool modules = stages[0].module != VK_NULL_HANDLE && stages[1].module != VK_NULL_HANDLE;
  const VkResult result = modules
      ? vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &create, nullptr, &pipeline_)
      : VK_ERROR_INITIALIZATION_FAILED;
  vkDestroyShaderModule(device_, stages[0].module, nullptr);
  vkDestroyShaderModule(device_, stages[1].module, nullptr);
  if (Failed(result)) {
    Destroy();
    throw std::runtime_error("the checkerboard pipeline failed: VkResult " + std::to_string(result));
  }
}

Checkerboard::~Checkerboard() {
  Destroy();
}

void Checkerboard::Destroy() {
  vkDestroyPipeline(device_, pipeline_, nullptr);
  vkDestroyPipelineLayout(device_, layout_, nullptr);
}

void Checkerboard::Record(VkCommandBuffer commands, VkExtent2D target, const PixelRect& region,
    const Toon::CompositeBackground& background) const {
  if (region.x0 >= region.x1 || region.y0 >= region.y1) return;
  const VkViewport viewport{0, 0, static_cast<float>(target.width),
      static_cast<float>(target.height), 0, 1};
  const VkRect2D scissor{{static_cast<std::int32_t>(region.x0), static_cast<std::int32_t>(region.y0)},
      {region.x1 - region.x0, region.y1 - region.y0}};
  vkCmdSetViewport(commands, 0, 1, &viewport);
  vkCmdSetScissor(commands, 0, 1, &scissor);
  vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
  const Constants constants{{background.color.x, background.color.y, background.color.z,
                                static_cast<float>(background.checker_size)},
      {background.alternate.x, background.alternate.y, background.alternate.z, 0},
      {static_cast<float>(region.x0), static_cast<float>(region.y0)}};
  vkCmdPushConstants(commands, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants),
      &constants);
  vkCmdDraw(commands, 3, 1, 0, 0);
}

} // namespace toon_kumihimo
