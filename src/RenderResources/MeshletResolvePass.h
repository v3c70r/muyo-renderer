#pragma once
/// @file
/// @brief Debug resolve for the meshlet visibility targets (#34, phase-1 debug view).
///
/// Reads the two R32_UINT visibility targets and the D32 depth target through heap sampled-image
/// descriptors and writes a colour image: a deterministic palette from the meshlet, instance and
/// triangle ids, shaded by reversed-Z depth. This is a visibility/debug view, not material lighting.

#include <vulkan/vulkan.h>

#include "MeshletVisibilityPass.h"
#include "RenderGraph/RenderGraphBuilder.h"

namespace Muyo
{
namespace MeshletResolve
{
inline constexpr const char* kNode = "MeshletResolve";
}  // namespace MeshletResolve

struct MeshletResolvePassCreateInfo
{
    VkExtent2D extent{};
    /// Graph-owned colour image to declare and write (e.g. the app's Composite target).
    const char* outputImage = nullptr;
    /// Imported full-screen quad vertex/index buffers (bound by `triangle.vert`).
    const char* vertexBuffer = nullptr;
    const char* indexBuffer = nullptr;
    uint32_t quadIndexCount = 0;
    uint32_t quadIndexOffset = 0;
};

/// Declare the debug resolve node, writing `createInfo.outputImage` from the meshlet visibility targets.
/// Requires `AddMeshletVisibilityPass` to have declared its nodes on the same builder first.
/// @throws std::runtime_error for a null output image name, a zero extent, or missing visibility resources.
void AddMeshletResolvePass(RenderGraph::RenderGraphBuilder& builder, const MeshletResolvePassCreateInfo& createInfo);
}  // namespace Muyo
