#pragma once
/// @file
/// @brief Render-graph pass for the first GPU-driven meshlet visibility slice (#34, Muyo M1).
///
/// The pass imports a `MeshletScene`'s read-only buffers, adds a compute cull node that writes
/// `VkDrawMeshTasksIndirectCommandEXT` commands/count plus a parallel draw-data array, and a mesh+fragment
/// node that draws those commands into two R32_UINT visibility targets and a D32 depth target. The pass
/// uses reversed-Z: the caller supplies a `[0,1]` projection that maps near to 1 and far to 0, and the
/// node clears depth to 0 with `CompareOp::GREATER`.
///
/// Two optional nodes extend that chain. When the scene declares dynamic streams (#49) a COPY node lands
/// the frame's queued `UpdatePositions`/`UpdateNormals`/`UpdateMeshletBounds` ranges ahead of the cull.
/// When the scene has `AlphaMask` meshlets (#48) the cull also emits a cut-out command stream and a
/// second mesh+fragment node draws it into the same targets after the opaque node: its fragment stage
/// samples the alpha mask and discards failed texels before the depth test, so the geometry behind a
/// cut-out hole stays visible instead of falling back to the clear colour.
///
/// `helloVulkan` uses this pass through `RenderPipeline` with a per-execution `cameraProvider` and
/// follows it with `MeshletResolvePass`; `MeshletSceneLoader` joins imported glTF nodes to packages.
/// Headless tests declare the pass directly with a static camera.

#include <vulkan/vulkan.h>

#include <functional>
#include <glm/glm.hpp>

#include "MeshletScene.h"
#include "RenderGraph/RenderGraphBuilder.h"
#include "RenderGraph/RenderGraphResources.h"

namespace Muyo
{
namespace MeshletVisibility
{
// Imported scene buffers.
inline constexpr const char* kPositions = "MeshletPositions";
inline constexpr const char* kNormals = "MeshletNormals";
inline constexpr const char* kUvs = "MeshletUvs";
inline constexpr const char* kMeshletVertexIndices = "MeshletVertexIndices";
inline constexpr const char* kMeshletTriangles = "MeshletTriangles";
inline constexpr const char* kMeshletRecords = "MeshletRecords";
inline constexpr const char* kCandidates = "MeshletCandidates";
inline constexpr const char* kInstances = "MeshletInstances";
// Cut-out alpha test (#48).
inline constexpr const char* kAlphaMask = "MeshletAlphaMask";
// Graph-owned intermediate resources.
inline constexpr const char* kDrawCommands = "MeshletDrawCommands";
inline constexpr const char* kDrawCount = "MeshletDrawCount";
inline constexpr const char* kDrawData = "MeshletDrawData";
inline constexpr const char* kCutoutDrawCommands = "MeshletCutoutDrawCommands";
inline constexpr const char* kCutoutDrawCount = "MeshletCutoutDrawCount";
inline constexpr const char* kCutoutDrawData = "MeshletCutoutDrawData";
// Readback/debug targets.
inline constexpr const char* kVisibilityMeshlet = "MeshletVisibilityMeshlet";
inline constexpr const char* kVisibilityTriangle = "MeshletVisibilityTriangle";
inline constexpr const char* kVisibilityDepth = "MeshletVisibilityDepth";
// Node names, for dependency queries and trace readability.
inline constexpr const char* kUploadNode = "MeshletUpload";
inline constexpr const char* kCullNode = "MeshletCull";
inline constexpr const char* kMeshNode = "MeshletVisibility";
inline constexpr const char* kCutoutNode = "MeshletCutout";

/// Convert a standard Vulkan [0,1] projection (near maps to 0, far to 1) to the reversed-Z projection
/// this pass uses (near maps to 1, far to 0). `Camera::GetProjMat()` in the app is the standard form.
glm::mat4 MakeReversedZProjection(const glm::mat4& projection);

/// @return The world-space camera position encoded by a view matrix (translation of its inverse).
glm::vec3 CameraPositionFromView(const glm::mat4& view);

/// Compose the reversed-Z meshlet view-projection and world-space eye from a camera's view matrix and its
/// standard Vulkan `[0,1]` projection. `helloVulkan`'s per-execution provider calls this each execution.
void BuildMeshletCamera(const glm::mat4& view, const glm::mat4& standardProjection, glm::mat4& viewProj,
                        glm::vec3& cameraPosition);
}  // namespace MeshletVisibility

struct MeshletVisibilityPassCreateInfo
{
    VkExtent2D extent{};
    /// Scene whose buffers were uploaded before the pass is declared. Must outlive the graph.
    MeshletScene* pScene = nullptr;
    /// Reversed-Z [0,1] view-projection; near maps to 1 and far to 0.
    glm::mat4 viewProj{1.0F};
    glm::vec3 cameraPosition{0.0F};
    /// Optional per-execution source of the camera used by the cull and mesh nodes. When set it overrides
    /// `viewProj`/`cameraPosition` on every Execute, which is how the app follows a moving camera.
    std::function<void(glm::mat4& viewProj, glm::vec3& cameraPosition)> cameraProvider;
    /// Alpha mask for the cut-out node (#48): a sampled image already in `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`
    /// (e.g. a `TextureResource` loaded with `LoadPixels`). Required when the scene has AlphaMask meshlets;
    /// ignored otherwise. One mask serves every cut-out meshlet; per-material masks are a later step.
    RenderGraph::IGraphImage* pAlphaMask = nullptr;
    /// Sampler-heap index used with `pAlphaMask`. Use nearest filtering for a 1-bit cut-out mask.
    uint32_t alphaMaskSamplerIndex = 0;
    /// Discard a cut-out texel when its alpha is below this value (glTF `alphaCutoff`).
    float alphaMaskCutoff = 0.5F;
};

/// Declare the meshlet cull and mesh-shader visibility nodes on `builder`.
///
/// The pass requires the mesh-shader tier and descriptor heap (Muyo M9 floor); culling is cone-based at
/// meshlet granularity and the raster pipeline uses `CullMode::NONE`, so per-triangle backface culling is
/// left to a later pass. Geometry/readback uses fixed heap slots, not buffer device addresses.
///
/// @throws std::runtime_error when the scene is null or not uploaded, the extent is zero, the device lacks
///         the mesh-shader tier / descriptor heap / sufficient push-data limit, or a declared buffer has
///         no heap slot at execution.
void AddMeshletVisibilityPass(RenderGraph::RenderGraphBuilder& builder,
                              const MeshletVisibilityPassCreateInfo& createInfo);
}  // namespace Muyo
