#include "FinalPass.h"

#include <optional>
#include <span>
#include <stdexcept>

#include "../GraphResourceNames.h"
#include "RenderResource.h"

using namespace Muyo;
using namespace Muyo::RenderGraph;

void Muyo::AddFinalPass(RenderGraphBuilder& builder, const FinalPassCreateInfo& createInfo)
{
    builder.AddNode(RenderGraphNodeCreateInfo{
        .nodeName = GraphNames::kFinalNode,
        .queueType = QueueType::GRAPHICS,
        .resourceUses =
            {
                ResourceUse{.handle = ResourceHandle(GraphNames::kComposite),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSceneVertices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::VERTEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kSceneIndices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::INDEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kPresent),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::PRESENT,
                            .kind = ResourceKind::IMAGE},
            },
        .shaderNames = {"triangle.vert", "final.frag.heap"},
        .psoDesc = {.vertexType = VertexType::GENERIC,
                    .rasterState = {.cullMode = CullMode::NONE},
                    // The quad is a blit; it has no depth attachment.
                    .depthStencilState = {.depthTestEnable = false, .depthWriteEnable = false},
                    // One colour attachment and no blending: the node overwrites every pixel.
                    .blendState = {.attachmentCount = 1}},
        .attachmentClearValues = {{{.color = {0.0F, 0.0F, 0.0F, 1.0F}}}},
        .execute = [indexCount = createInfo.quadIndexCount, indexOffset = createInfo.quadIndexOffset,
                    samplerIndex = createInfo.samplerIndex](RenderGraphNodeContext& ctx)
        {
            struct FinalPush
            {
                uint32_t image;
                uint32_t sampler;
            };
            const std::optional<uint32_t> composite = ctx.GetHeapIndex(GraphNames::kComposite, ResourceUsage::SAMPLED);
            if (!composite.has_value())
            {
                throw std::runtime_error("helloVulkan: the FINAL node's composite has no heap index.");
            }
            const FinalPush push{*composite, samplerIndex};
            // The graph requires the push block on every execution, even one that draws nothing.
            ctx.PushData(0, std::as_bytes(std::span{&push, 1}));

            const auto* pVertices =
                dynamic_cast<const BufferResource*>(ctx.resolveResource(GraphNames::kSceneVertices));
            const auto* pIndices = dynamic_cast<const BufferResource*>(ctx.resolveResource(GraphNames::kSceneIndices));
            if (pVertices == nullptr || pIndices == nullptr) return;
            VkDeviceSize offset = 0;
            VkBuffer vertexBuffer = pVertices->buffer();
            vkCmdBindVertexBuffers(ctx.commandBuffer, 0, 1, &vertexBuffer, &offset);
            vkCmdBindIndexBuffer(ctx.commandBuffer, pIndices->buffer(), 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(ctx.commandBuffer, indexCount, 1, indexOffset, 0, 0);
        }});
}
