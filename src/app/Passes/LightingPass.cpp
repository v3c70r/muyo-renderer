#include "LightingPass.h"

#include <optional>
#include <span>
#include <stdexcept>

#include "../GraphResourceNames.h"
#include "../ScenePushData.h"
#include "Camera.h"
#include "MeshVertex.h"
#include "VertexBuffer.h"

using namespace Muyo;
using namespace Muyo::RenderGraph;

void Muyo::AddLightingPass(RenderGraphBuilder& builder, const LightingPassCreateInfo& createInfo)
{
    // Same format and usage as the GBuffer colour targets: sampled by UI/Final, written here.
    builder.AddResource(ResourceHandle(GraphNames::kComposite),
                        ImageResourceDesc{.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                          .extent = createInfo.extent,
                                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT});

    builder.AddNode(RenderGraphNodeCreateInfo{
        .nodeName = GraphNames::kLightingNode,
        .queueType = QueueType::GRAPHICS,
        .resourceUses =
            {
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferPositionAO),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferAlbedoTransmittance),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGBufferNormalRoughness),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kGbufferMetalnessTranslucency),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kLightCount),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::UNIFORM_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kLightData),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::STORAGE_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSceneVertices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::VERTEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSceneIndices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::INDEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kComposite),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
            },
        .shaderNames = {"triangle.vert", "lighting.frag.heap"},
        .psoDesc = {.vertexType = VertexType::GENERIC,
                    .rasterState = {.cullMode = CullMode::NONE},
                    .depthStencilState = {.depthTestEnable = false, .depthWriteEnable = false},
                    // A full-screen overwrite: no blending, matching the deleted lighting pass.
                    .blendState = {.attachmentCount = 1, .attachments = {{{.blendEnable = false}}}}},
        .execute = [pCamera = createInfo.pCamera, sampler = createInfo.samplerIndex,
                    indexCount = createInfo.quadIndexCount,
                    indexOffset = createInfo.quadIndexOffset](RenderGraphNodeContext& ctx)
        {
            const std::optional<uint32_t> positionAO =
                ctx.GetHeapIndex(GraphNames::kGBufferPositionAO, ResourceUsage::SAMPLED);
            const std::optional<uint32_t> albedo =
                ctx.GetHeapIndex(GraphNames::kGBufferAlbedoTransmittance, ResourceUsage::SAMPLED);
            const std::optional<uint32_t> normal =
                ctx.GetHeapIndex(GraphNames::kGBufferNormalRoughness, ResourceUsage::SAMPLED);
            const std::optional<uint32_t> metalness =
                ctx.GetHeapIndex(GraphNames::kGbufferMetalnessTranslucency, ResourceUsage::SAMPLED);
            const std::optional<uint32_t> lightCount =
                ctx.GetHeapIndex(GraphNames::kLightCount, ResourceUsage::UNIFORM_BUFFER);
            const std::optional<uint32_t> lightData =
                ctx.GetHeapIndex(GraphNames::kLightData, ResourceUsage::STORAGE_BUFFER);
            if (!positionAO.has_value() || !albedo.has_value() || !normal.has_value() || !metalness.has_value() ||
                !lightCount.has_value() || !lightData.has_value())
            {
                throw std::runtime_error("helloVulkan: the LIGHTING node's inputs have no heap index.");
            }
            LightingPush push{};
            push.mView = pCamera->GetViewMat();
            push.positionAO = glm::uvec2(*positionAO, 0);
            push.albedoTransmittance = glm::uvec2(*albedo, 0);
            push.normalRoughness = glm::uvec2(*normal, 0);
            push.metalnessTranslucency = glm::uvec2(*metalness, 0);
            push.lightCount = glm::uvec2(*lightCount, 0);
            push.lightData = glm::uvec2(*lightData, 0);
            push.sampler = sampler;
            ctx.PushData(0, std::as_bytes(std::span{&push, 1}));

            const auto* pVertices = ctx.GetResource<VertexBuffer<Vertex>>(GraphNames::kSceneVertices);
            const auto* pIndices = ctx.GetResource<IndexBuffer>(GraphNames::kSceneIndices);
            if (pVertices == nullptr || pIndices == nullptr) return;
            VkDeviceSize offset = 0;
            VkBuffer vertexBuffer = pVertices->buffer();
            vkCmdBindVertexBuffers(ctx.commandBuffer, 0, 1, &vertexBuffer, &offset);
            vkCmdBindIndexBuffer(ctx.commandBuffer, pIndices->buffer(), 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(ctx.commandBuffer, indexCount, 1, indexOffset, 0, 0);
        }});
}
