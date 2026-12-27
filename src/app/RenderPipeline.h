// The app's render pipeline: assembles the per-pass node files into one render graph.
//
// helloVulkan.cpp used to declare every node inline. The passes now live in Passes/ (one file each),
// and this class is the single place that knows the whole frame: it prepares the graph-only scene
// buffers, imports the app-owned resources, registers the passes in order and wires their
// dependencies. The app keeps the platform, scene, camera, overlay and swapchain work, and drives
// the pipeline once per frame (ImportFrameResources -> Build -> Execute).
//
// This is app-layer code: it reads the same resource-manager singletons the app itself uses. The
// graph library underneath still receives its device/allocator/heap by construction (services).

#pragma once
#include <imgui.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <memory>

#include "DescriptorHeapService.h"
#include "RenderGraph/RenderGraphBuilder.h"
#include "VertexBuffer.h"

namespace Muyo
{
class Camera;
class DebugUIOverlay;
class MeshletScene;
class Swapchain;
class TextureResource;
struct DrawLists;

/// The resources that change every frame and are re-imported before each execution.
struct RenderPipelineFrameResources
{
    /// The acquired swapchain image; replaces the declaration-time placeholder.
    RenderGraph::IGraphResource* pPresent = nullptr;
    VertexBuffer<ImDrawVert>* pUIVertices = nullptr;  ///< This image's UI vertex buffer.
    IndexBuffer* pUIIndices = nullptr;                ///< This image's UI index buffer.
    /// The current environment-map preview; the UI may have reloaded it during BuildFrame.
    TextureResource* pEnvMap = nullptr;
};

/// Everything the pipeline needs at construction. Pointers are borrowed: each must outlive the
/// pipeline (the app owns them all in the same scope).
struct RenderPipelineCreateInfo
{
    /// Scene-target extent (the manager's viewport). The targets keep it across a window resize;
    /// Final stretches the composite into the recreated swapchain.
    VkExtent2D sceneExtent{};
    /// Builder slots; must match the heap's configured in-flight count.
    uint32_t inFlightCount = 1;
    Camera* pCamera = nullptr;                        ///< View/projection source for GBUFFER and LIGHTING.
    DebugUIOverlay* pOverlay = nullptr;               ///< Font texture and per-frame draw data for UI.
    DescriptorSlot uiSampler{};                       ///< Clamp sampler: GBuffer reads, UI and Final.
    DescriptorSlot materialSampler{};                 ///< Repeat sampler: GBUFFER material textures.
    Swapchain* pSwapchain = nullptr;                  ///< Image 0 is the declaration-time Present placeholder.
    VertexBuffer<ImDrawVert>* pUIVertices = nullptr;  ///< Image 0's UI buffers, likewise placeholders.
    IndexBuffer* pUIIndices = nullptr;
    /// The gathered draw lists; the opaque list becomes GBUFFER's indirect commands. Used only
    /// during construction.
    const DrawLists* pDrawLists = nullptr;
    /// When non-null, the frame renders the meshlet visibility path (MeshletCull -> MeshletVisibility ->
    /// MeshletResolve -> UI -> Final) instead of GBUFFER -> LIGHTING -> UI -> Final. The scene must be
    /// uploaded and outlive the pipeline; `pCamera` drives the cull and mesh nodes every execution.
    MeshletScene* pMeshletScene = nullptr;
    /// Alpha mask for the meshlet path's cut-out node (#48), already in SHADER_READ_ONLY_OPTIMAL. When
    /// the scene has AlphaMask meshlets and this is null, the pipeline uploads a 1x1 opaque mask, which
    /// makes every cut-out texel pass (the pre-#48 look) rather than refusing to build. The debug
    /// resolve binds no material textures, so one mask per scene is all it can offer today.
    RenderGraph::IGraphImage* pMeshletAlphaMask = nullptr;
    /// Sampler for `pMeshletAlphaMask` (nearest filtering keeps a 1-bit cut-out mask 1-bit). Ignored for
    /// the opaque fallback mask, which uses `materialSampler`.
    DescriptorSlot meshletAlphaMaskSampler{};
};

/// Owns the render graph builder and the assembled pipeline. The default frame is
/// GBUFFER -> LIGHTING -> UI -> Final; with `pMeshletScene` set it is
/// MeshletCull -> MeshletVisibility -> MeshletResolve -> UI -> Final (the debug resolve writes Composite).
class RenderPipeline
{
public:
    /// Prepare the graph-only scene buffers, import the app's resources, declare the passes and
    /// their dependencies. Throws (with the app's "helloVulkan:" messages) when a scene input is
    /// missing, exactly as the inline declaration did.
    RenderPipeline(const RenderGraph::RenderGraphServices& services, const RenderPipelineCreateInfo& createInfo);

    RenderPipeline(const RenderPipeline&) = delete;
    RenderPipeline& operator=(const RenderPipeline&) = delete;

    /// Forwarded to the builder; the sink's presence turns execution tracing on.
    void SetTraceSink(std::function<void(RenderGraph::RenderGraphTrace)> sink);
    /// Re-import the per-frame resources (acquired image, this image's UI buffers, current env map).
    void ImportFrameResources(const RenderPipelineFrameResources& frameResources);
    /// Compile the graph; cheap and cached for an unchanged declaration.
    void Build();
    /// Record and submit one execution with the frame's external semaphores.
    void Execute(const RenderGraph::RenderGraphExecuteInfo& executeInfo);
    /// Release pipelines/command buffers after a swapchain recreation (call after the device is idle).
    void ReleaseCachedDeviceObjects();

private:
    RenderGraph::RenderGraphBuilder m_builder;
    /// The opaque fallback mask, owned so the graph can import it for the pipeline's lifetime.
    std::unique_ptr<TextureResource> m_pMeshletAlphaMaskFallback;
};
}  // namespace Muyo
