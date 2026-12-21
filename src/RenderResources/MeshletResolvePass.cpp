#include "MeshletResolvePass.h"

#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

#include "RenderGraph/RenderGraphResources.h"
#include "RenderResource.h"

namespace Muyo
{
namespace
{
[[noreturn]] void Fail(const std::string& message) { throw std::runtime_error("MeshletResolve: " + message); }

uint32_t RequiredHeapIndex(RenderGraph::RenderGraphNodeContext& context, const char* name)
{
    const std::optional<uint32_t> index = context.GetHeapIndex(name, RenderGraph::ResourceUsage::SAMPLED);
    if (!index.has_value())
    {
        Fail(std::string("node '") + name + "' has no heap index; the debug resolve needs sampled visibility images");
    }
    return *index;
}

struct MeshletResolvePush
{
    glm::uvec2 meshletIds;
    glm::uvec2 topology;
    glm::uvec2 depth;
    glm::vec2 extent;
};
static_assert(sizeof(MeshletResolvePush) == 32, "meshletResolve.frag.heap expects a 32-byte push block");
}  // namespace

void AddMeshletResolvePass(RenderGraph::RenderGraphBuilder& builder, const MeshletResolvePassCreateInfo& createInfo)
{
    using namespace RenderGraph;
    if (createInfo.outputImage == nullptr || createInfo.outputImage[0] == '\0')
    {
        Fail("create info has no output image name");
    }
    if (createInfo.extent.width == 0 || createInfo.extent.height == 0)
    {
        Fail("extent must be non-zero");
    }
    if (createInfo.vertexBuffer == nullptr || createInfo.indexBuffer == nullptr)
    {
        Fail("create info has no quad vertex/index buffer name");
    }

    builder.AddResource(createInfo.outputImage,
                        ImageResourceDesc{.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                          .extent = createInfo.extent,
                                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT});

    builder.AddNode(RenderGraphNodeCreateInfo{
        .nodeName = MeshletResolve::kNode,
        .queueType = QueueType::GRAPHICS,
        .resourceUses =
            {
                ResourceUse{.handle = ResourceHandle(MeshletVisibility::kVisibilityMeshlet),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(MeshletVisibility::kVisibilityTriangle),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(MeshletVisibility::kVisibilityDepth),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::SAMPLED,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(createInfo.outputImage),
                            .io = ResourceIOType::WRITE,
                            .usage = ResourceUsage::COLOR_ATTACHMENT,
                            .kind = ResourceKind::IMAGE},
                ResourceUse{.handle = ResourceHandle(createInfo.vertexBuffer),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::VERTEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
                ResourceUse{.handle = ResourceHandle(createInfo.indexBuffer),
                            .io = ResourceIOType::READ,
                            .usage = ResourceUsage::INDEX_BUFFER,
                            .kind = ResourceKind::BUFFER},
            },
        .shaderNames = {"triangle.vert", "meshletResolve.frag.heap"},
        .psoDesc = {.vertexType = VertexType::GENERIC,
                    .rasterState = {.cullMode = CullMode::NONE},
                    .depthStencilState = {.depthTestEnable = false, .depthWriteEnable = false},
                    .blendState = {.attachmentCount = 1,
                                   .attachments = {{{.blendEnable = false,
                                                     .colorWriteMask =
                                                         VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT}}}}},
        .attachmentClearValues = {{{.color = {0.035F, 0.04F, 0.055F, 1.0F}}}},
        .execute = [extent = createInfo.extent, vertexBuffer = std::string(createInfo.vertexBuffer),
                    indexBuffer = std::string(createInfo.indexBuffer), indexCount = createInfo.quadIndexCount,
                    indexOffset = createInfo.quadIndexOffset](RenderGraphNodeContext& context)
        {
            MeshletResolvePush push{};
            push.meshletIds = glm::uvec2(RequiredHeapIndex(context, MeshletVisibility::kVisibilityMeshlet), 0);
            push.topology = glm::uvec2(RequiredHeapIndex(context, MeshletVisibility::kVisibilityTriangle), 0);
            push.depth = glm::uvec2(RequiredHeapIndex(context, MeshletVisibility::kVisibilityDepth), 0);
            push.extent = glm::vec2(static_cast<float>(extent.width), static_cast<float>(extent.height));
            context.PushData(0, std::as_bytes(std::span{&push, 1}));

            const auto* pVertices = dynamic_cast<const BufferResource*>(context.resolveResource(vertexBuffer));
            const auto* pIndices = dynamic_cast<const BufferResource*>(context.resolveResource(indexBuffer));
            if (pVertices == nullptr || pIndices == nullptr) return;
            VkDeviceSize offset = 0;
            VkBuffer vkVertexBuffer = pVertices->buffer();
            vkCmdBindVertexBuffers(context.commandBuffer, 0, 1, &vkVertexBuffer, &offset);
            vkCmdBindIndexBuffer(context.commandBuffer, pIndices->buffer(), 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(context.commandBuffer, indexCount, 1, indexOffset, 0, 0);
        }});
    builder.AddDependency(MeshletVisibility::kMeshNode, MeshletResolve::kNode);
}
}  // namespace Muyo
