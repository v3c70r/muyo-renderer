// The Final pass: blits Composite into the acquired swapchain image.
//
// Split out of src/app/helloVulkan.cpp; the node declaration and its execute callback are unchanged.
// The quad stretch is what lets the scene targets keep their creation extent across a window resize
// (muyo-renderer#14 owns the camera aspect).

#pragma once
#include <cstdint>

#include "RenderGraph/RenderGraphBuilder.h"

namespace Muyo
{
/// What the Final node needs beyond its imported resources.
struct FinalPassCreateInfo
{
    uint32_t quadIndexCount = 0;   ///< Index count of the full-screen quad in SceneIndices.
    uint32_t quadIndexOffset = 0;  ///< First index of the full-screen quad in SceneIndices.
    uint32_t samplerIndex = 0;     ///< Heap index of the clamp sampler for the composite read.
};

/// Declare the Final node on `builder`. Composite and Present must already be declared/imported.
void AddFinalPass(RenderGraph::RenderGraphBuilder& builder, const FinalPassCreateInfo& createInfo);
}  // namespace Muyo
