// The LIGHTING pass: direct lighting over the GBuffer, drawn as a full-screen quad into Composite.
//
// Split out of src/app/helloVulkan.cpp; the node declaration and its execute callback are unchanged.
// The pass declares Composite, the target it writes; the UI and Final passes read it afterwards.

#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>

#include "RenderGraph/RenderGraphBuilder.h"

namespace Muyo
{
class Camera;

/// What the LIGHTING node needs beyond its imported resources.
struct LightingPassCreateInfo
{
    VkExtent2D extent{};           ///< Extent of the Composite target (the manager's viewport).
    Camera* pCamera = nullptr;     ///< View-matrix source; must outlive the graph.
    uint32_t samplerIndex = 0;     ///< Heap index of the clamp sampler for the GBuffer reads.
    uint32_t quadIndexCount = 0;   ///< Index count of the full-screen quad in SceneIndices.
    uint32_t quadIndexOffset = 0;  ///< First index of the full-screen quad in SceneIndices.
};

/// Declare the Composite target and the LIGHTING node on `builder`.
/// The GBuffer targets and the light buffers must already be declared/imported.
void AddLightingPass(RenderGraph::RenderGraphBuilder& builder, const LightingPassCreateInfo& createInfo);
}  // namespace Muyo
