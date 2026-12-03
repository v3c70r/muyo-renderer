#include "GBufferPass.h"

#include <optional>
#include <span>
#include <stdexcept>

#include "../GraphResourceNames.h"
#include "../ScenePushData.h"
#include "Camera.h"
#include "DrawCommandBuffer.h"
#include "MeshVertex.h"
#include "VertexBuffer.h"

using namespace Muyo;
using namespace Muyo::RenderGraph;

void Muyo::AddGBufferPass(RenderGraphBuilder& builder, const GBufferPassCreateInfo& createInfo)
{
    const auto addSceneColorTarget = [&builder, extent = createInfo.extent](const char* name)
    {
        builder.AddResource(ResourceHandle(name), ImageResourceDesc{.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                                                    .extent = extent,
                                                                    .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                                             VK_IMAGE_USAGE_SAMPLED_BIT});
    };
    addSceneColorTarget(GraphNames::kGBufferPositionAO);
    addSceneColorTarget(GraphNames::kGBufferAlbedoTransmittance);
    addSceneColorTarget(GraphNames::kGBufferNormalRoughness);
    addSceneColorTarget(GraphNames::kGbufferMetalnessTranslucency);
    builder.AddResource(
        GraphNames::kGBufferDepth,
        ImageResourceDesc{.format = VK_FORMAT_D32_SFLOAT,
                          .extent = createInfo.extent,
                          .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT});

    builder.AddNode(RenderGraphNodeCreateInfo{
        .nodeName = GraphNames::kGBufferNode,
        .queueType = QueueType::GRAPHICS,
        .resourceUses =
            {
                ResourceUse{.handle = ResourceHandle(GraphNames::kPerObjData),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::STORAGE_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSubmeshMaterials),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::STORAGE_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferMaterials),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::STORAGE_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kTextureTable),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::STORAGE_BUFFER,
                            .kind = ResourceKind::BUFFER},
                // INDIRECT_BUFFER rather than DRAW_COMMAND_BUFFER: the legacy DrawCommandBuffer
                // has no SHADER_DEVICE_ADDRESS usage and no shader reads it, so the
                // draw-command role would acquire an unnecessary heap descriptor and call
                // vkGetBufferDeviceAddress on a buffer that cannot answer it.
                ResourceUse{.handle = ResourceHandle(GraphNames::kDrawCommands),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::INDIRECT_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSceneVertices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::VERTEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSceneIndices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::INDEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferPositionAO),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferAlbedoTransmittance),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferNormalRoughness),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGbufferMetalnessTranslucency),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferDepth),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::DEPTH_STENCIL_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
            },
        .shaderNames = {"GBuffer.vert.heap", "GBuffer.frag.heap"},
        .psoDesc = {.vertexType = VertexType::GENERIC,
                    // The legacy pass did not cull, so neither does this one.
                    .rasterState = {.cullMode = CullMode::NONE},
                    .depthStencilState = {.depthTestEnable = true, .depthWriteEnable = true},
                    // One entry per colour attachment: a mismatch fails pipeline creation
                    // (VUID-VkGraphicsPipelineCreateInfo-renderPass-06055).
                    .blendState = {.attachmentCount = 4,
                                   .attachments = {{{.blendEnable = false},
                                                    {.blendEnable = false},
                                                    {.blendEnable = false},
                                                    {.blendEnable = false}}}}},
        .attachmentClearValues = {VkClearValue{.color = {0.0F, 0.0F, 0.0F, 0.0F}},
                                  VkClearValue{.color = {0.0F, 0.0F, 0.0F, 0.0F}},
                                  VkClearValue{.color = {0.0F, 0.0F, 0.0F, 0.0F}},
                                  VkClearValue{.color = {0.0F, 0.0F, 0.0F, 0.0F}}},
        .execute = [pCamera = createInfo.pCamera, sampler = createInfo.materialSamplerIndex,
                    drawCount = createInfo.drawCount](RenderGraphNodeContext& ctx)
        {
            const std::optional<uint32_t> perObj =
                ctx.GetHeapIndex(GraphNames::kPerObjData, ResourceUsage::STORAGE_BUFFER);
            const std::optional<uint32_t> submeshMaterials =
                ctx.GetHeapIndex(GraphNames::kSubmeshMaterials, ResourceUsage::STORAGE_BUFFER);
            const std::optional<uint32_t> materials =
                ctx.GetHeapIndex(GraphNames::kGBufferMaterials, ResourceUsage::STORAGE_BUFFER);
            const std::optional<uint32_t> table =
                ctx.GetHeapIndex(GraphNames::kTextureTable, ResourceUsage::STORAGE_BUFFER);
            if (!perObj.has_value() || !submeshMaterials.has_value() || !materials.has_value() || !table.has_value())
            {
                throw std::runtime_error("helloVulkan: the GBUFFER node's buffers have no heap index.");
            }
            GBufferPush push{};
            push.mView = pCamera->GetViewMat();
            push.mProj = pCamera->GetProjMat();
            push.perObjData = glm::uvec2(*perObj, 0);
            push.submeshMaterials = glm::uvec2(*submeshMaterials, 0);
            push.materials = glm::uvec2(*materials, 0);
            push.textureTable = glm::uvec2(*table, 0);
            push.sampler = sampler;
            ctx.PushData(0, std::as_bytes(std::span{&push, 1}));

            const auto* pVertices = ctx.GetResource<VertexBuffer<Vertex>>(GraphNames::kSceneVertices);
            const auto* pIndices = ctx.GetResource<IndexBuffer>(GraphNames::kSceneIndices);
            const auto* pDrawBuffers =
                ctx.GetResource<DrawCommandBuffer<VkDrawIndexedIndirectCommand>>(GraphNames::kDrawCommands);
            if (pVertices == nullptr || pIndices == nullptr || pDrawBuffers == nullptr) return;
            VkDeviceSize offset = 0;
            VkBuffer vertexBuffer = pVertices->buffer();
            vkCmdBindVertexBuffers(ctx.commandBuffer, 0, 1, &vertexBuffer, &offset);
            vkCmdBindIndexBuffer(ctx.commandBuffer, pIndices->buffer(), 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexedIndirect(ctx.commandBuffer, pDrawBuffers->buffer(), 0, drawCount,
                                     pDrawBuffers->GetStride());
        }});
}
