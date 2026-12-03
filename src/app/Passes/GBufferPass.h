// The GBUFFER pass: draws the opaque draw list into the four GBuffer targets plus depth.
//
// Split out of src/app/helloVulkan.cpp; the node declaration and its execute callback are unchanged.
// The pass declares the targets it writes, so a reader sees the pass's outputs next to its draws.
// Its inputs (per-object data, flattened materials, texture table, indirect commands) are imported
// by RenderPipeline under the handles in GraphResourceNames.h.

#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>

#include "RenderGraph/RenderGraphBuilder.h"

namespace Muyo
{
class Camera;

/// What the GBUFFER node needs beyond its imported resources.
struct GBufferPassCreateInfo
{
    VkExtent2D extent{};                ///< Extent of the GBuffer targets (the manager's viewport).
    Camera* pCamera = nullptr;          ///< View/projection source; must outlive the graph.
    uint32_t materialSamplerIndex = 0;  ///< Heap index of the repeat sampler for material textures.
    uint32_t drawCount = 0;             ///< Real commands in DrawCommands; the buffer may be larger.
};

/// Declare the GBuffer colour/depth targets and the GBUFFER node on `builder`.
/// The imported resources the node reads must already be declared (RenderPipeline does that first).
void AddGBufferPass(RenderGraph::RenderGraphBuilder& builder, const GBufferPassCreateInfo& createInfo);
}  // namespace Muyo
