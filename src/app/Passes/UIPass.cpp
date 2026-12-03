#include "UIPass.h"

#include <algorithm>
#include <optional>
#include <span>
#include <stdexcept>

#include "../GraphResourceNames.h"
#include "Debug/DebugUIOverlay.h"
#include "RenderResource.h"
#include "glm/glm.hpp"

using namespace Muyo;
using namespace Muyo::RenderGraph;

void Muyo::AddUIPass(RenderGraphBuilder& builder, const UIPassCreateInfo& createInfo)
{
    builder.AddNode(RenderGraphNodeCreateInfo{
        .nodeName = GraphNames::kUINode,
        .queueType = QueueType::GRAPHICS,
        .resourceUses =
            {
                ResourceUse{.handle = ResourceHandle(GraphNames::kFont),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kEnvMap),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(GraphNames::kUIVertices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::VERTEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kUIIndices),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::INDEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(GraphNames::kComposite),
                            .io = ResourceIOType::READ_WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
            },
        .shaderNames = {"ui.vert.slang", "ui.frag.heap"},
        .psoDesc = {.vertexType = VertexType::UI,
                    .rasterState = {.cullMode = CullMode::NONE},
                    .depthStencilState = {.depthTestEnable = false, .depthWriteEnable = false},
                    // Alpha blending, matching the legacy UI: the font carries glyph coverage in its
                    // alpha, and the env-map preview is opaque but drawn with the same state.
                    .blendState = {.attachmentCount = 1,
                                   .attachments = {{{.blendEnable = true,
                                                     .srcColor = BlendFactor::SRC_ALPHA,
                                                     .dstColor = BlendFactor::ONE_MINUS_SRC_ALPHA,
                                                     .srcAlpha = BlendFactor::ONE,
                                                     .dstAlpha = BlendFactor::ZERO}}}}},
        .execute = [pOverlay = createInfo.pOverlay, samplerIndex = createInfo.samplerIndex](RenderGraphNodeContext& ctx)
        {
            struct UIPush
            {
                glm::vec2 scale;
                glm::vec2 translate;
                uint32_t image;
                uint32_t sampler;
            };
            const std::optional<uint32_t> fontImage = ctx.GetHeapIndex(GraphNames::kFont, ResourceUsage::SAMPLED);
            const std::optional<uint32_t> envMapImage = ctx.GetHeapIndex(GraphNames::kEnvMap, ResourceUsage::SAMPLED);
            if (!fontImage.has_value())
            {
                throw std::runtime_error("helloVulkan: the UI node's font has no heap index.");
            }
            const ImGuiIO& io = ImGui::GetIO();
            const glm::vec2 scale = (io.DisplaySize.x > 0.0F && io.DisplaySize.y > 0.0F)
                                        ? glm::vec2(2.0F / io.DisplaySize.x, 2.0F / io.DisplaySize.y)
                                        : glm::vec2(0.0F);
            const glm::vec2 translate(-1.0F);
            // The graph requires the push block on every execution, even one that draws nothing.
            const UIPush fallback{scale, translate, *fontImage, samplerIndex};
            ctx.PushData(0, std::as_bytes(std::span{&fallback, 1}));

            ImDrawData* pDrawData = pOverlay->GetDrawData();
            if (pDrawData == nullptr || pDrawData->TotalVtxCount == 0) return;
            const auto* pVertices = dynamic_cast<const BufferResource*>(ctx.resolveResource(GraphNames::kUIVertices));
            const auto* pIndices = dynamic_cast<const BufferResource*>(ctx.resolveResource(GraphNames::kUIIndices));
            if (pVertices == nullptr || pIndices == nullptr) return;

            VkDeviceSize offset = 0;
            VkBuffer vertexBuffer = pVertices->buffer();
            vkCmdBindVertexBuffers(ctx.commandBuffer, 0, 1, &vertexBuffer, &offset);
            vkCmdBindIndexBuffer(ctx.commandBuffer, pIndices->buffer(), 0, VK_INDEX_TYPE_UINT16);

            int32_t vertexOffset = 0;
            uint32_t indexOffset = 0;
            for (int n = 0; n < pDrawData->CmdListsCount; ++n)
            {
                const ImDrawList* pList = pDrawData->CmdLists[n];
                for (int j = 0; j < pList->CmdBuffer.Size; ++j)
                {
                    const ImDrawCmd& drawCmd = pList->CmdBuffer[j];
                    // 0 is the font; 1 is the environment-map preview the debug page asks for.
                    uint32_t image = *fontImage;
                    if (drawCmd.GetTexID() == kEnvMapTextureId && envMapImage.has_value())
                    {
                        image = *envMapImage;
                    }
                    const UIPush push{scale, translate, image, samplerIndex};
                    ctx.PushData(0, std::as_bytes(std::span{&push, 1}));
                    const VkRect2D scissor{{static_cast<int32_t>(std::max(drawCmd.ClipRect.x, 0.0F)),
                                            static_cast<int32_t>(std::max(drawCmd.ClipRect.y, 0.0F))},
                                           {static_cast<uint32_t>(drawCmd.ClipRect.z - drawCmd.ClipRect.x),
                                            static_cast<uint32_t>(drawCmd.ClipRect.w - drawCmd.ClipRect.y)}};
                    vkCmdSetScissor(ctx.commandBuffer, 0, 1, &scissor);
                    vkCmdDrawIndexed(ctx.commandBuffer, drawCmd.ElemCount, 1, indexOffset, vertexOffset, 0);
                    indexOffset += drawCmd.ElemCount;
                }
                vertexOffset += pList->VtxBuffer.Size;
            }
        }});
}
