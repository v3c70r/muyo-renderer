#include "RenderPipeline.h"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#include "Camera.h"
#include "Debug/DebugUIOverlay.h"
#include "DrawCommandBuffer.h"
#include "Geometry.h"
#include "GraphResourceNames.h"
#include "Material.h"
#include "MeshResourceManager.h"
#include "MeshletResolvePass.h"
#include "MeshletScene.h"
#include "MeshletVisibilityPass.h"
#include "Passes/FinalPass.h"
#include "Passes/GBufferPass.h"
#include "Passes/LightingPass.h"
#include "Passes/UIPass.h"
#include "PerObjResourceManager.h"
#include "RenderResourceManager.h"
#include "RenderResourceNames.h"
#include "Scene.h"
#include "ScenePushData.h"
#include "SharedStructures.h"
#include "Swapchain.h"
#include "Texture.h"
#include "UniformBuffer.h"

using namespace Muyo;
using namespace Muyo::RenderGraph;

RenderPipeline::RenderPipeline(const RenderGraphServices& services, const RenderPipelineCreateInfo& createInfo)
    : m_builder(services, createInfo.inFlightCount)
{
    TextureResource* pEnvMap = GetRenderResourceManager()->GetResource<TextureResource>("EnvMap");
    if (pEnvMap == nullptr)
    {
        throw std::runtime_error("helloVulkan: the environment map texture was not created.");
    }

    const MeshVertexResources& meshResources = GetMeshResourceManager()->GetMeshVertexResources();
    if (meshResources.m_pVertexBuffer == nullptr || meshResources.m_pIndexBuffer == nullptr)
    {
        throw std::runtime_error("helloVulkan: the quad mesh buffers were not uploaded.");
    }
    const Mesh& quad = GetMeshResourceManager()->GetQuad();

    // The meshlet path replaces GBUFFER + LIGHTING with the mesh-shader visibility pass and its debug
    // resolve; none of the G-buffer scene buffers or indirect draw commands are needed for that frame.
    const bool bMeshletPath = createInfo.pMeshletScene != nullptr;

    DrawCommandBuffer<VkDrawIndexedIndirectCommand>* pGBufferDrawCommands = nullptr;
    StorageBuffer<uint32_t>* pMaterialTextureTable = nullptr;
    StorageBuffer<PerObjData>* pPerObj = nullptr;
    UniformBuffer<uint32_t>* pLightCount = nullptr;
    StorageBuffer<LightData>* pLightData = nullptr;
    StorageBuffer<uint32_t>* pSubmeshMaterials = nullptr;
    StorageBuffer<GBufferMaterial>* pGBufferMaterials = nullptr;
    uint32_t gbufferDrawCount = 0;

    if (!bMeshletPath)
    {
        // The GBUFFER node draws the opaque list with one indirect command per submesh, built once here.
        // This is the legacy RenderPassGBuffer::RecordCommandBuffers construction, moved out of the
        // deleted pass: firstInstance packs (object, submesh), which the shader unpacks again.
        std::vector<VkDrawIndexedIndirectCommand> gbufferDrawCommands;
        for (const SceneNode* pGeometryNode : createInfo.pDrawLists->m_aDrawLists[DrawLists::DL_OPAQUE])
        {
            const Geometry* pGeometry = static_cast<const GeometrySceneNode*>(pGeometryNode)->GetGeometry();
            uint32_t submeshIndex = 0;
            for (const auto& pSubmesh : pGeometry->getSubmeshes())
            {
                const uint32_t currentSubmeshIndex = submeshIndex++;
                if (pSubmesh->GetMaterial().IsTransparent())
                {
                    continue;
                }
                const Mesh& mesh = GetMeshResourceManager()->GetMesh(pSubmesh->GetMeshIndex());
                VkDrawIndexedIndirectCommand drawCommand{};
                drawCommand.indexCount = mesh.m_nIndexCount;
                drawCommand.instanceCount = 1;
                drawCommand.firstIndex = mesh.m_nIndexOffset;
                drawCommand.vertexOffset = 0;
                drawCommand.firstInstance = PackSubmeshObjectIndex(pGeometryNode->GetPerObjId(), currentSubmeshIndex);
                gbufferDrawCommands.push_back(drawCommand);
            }
        }
        // The buffer must exist even for an empty list so the node's declared use resolves; the draw
        // count, not the buffer size, says how many commands are real.
        gbufferDrawCount = static_cast<uint32_t>(gbufferDrawCommands.size());
        if (gbufferDrawCommands.empty()) gbufferDrawCommands.push_back(VkDrawIndexedIndirectCommand{});
        pGBufferDrawCommands =
            GetRenderResourceManager()->GetDrawCommandBuffer("GBUFFER draw commands", gbufferDrawCommands);

        // ── Material texture table ───────────────────────────────────────────────────────────
        // PBRMaterial::textureIds are TextureResourceManager indices, not heap indices, and an
        // imported texture's heap slot is per-execution. So every material texture gets one static
        // sampled-image descriptor, and a small storage buffer maps the manager index to it. The
        // images are static, read-only, written once and retired with the heap; the graph does not
        // declare them as uses, because nothing writes them and there is no barrier to order.
        const auto& sceneTextures = GetTextureResourceManager()->GetTextures();
        std::vector<uint32_t> materialTextureTable;
        materialTextureTable.reserve(sceneTextures.size());
        for (const auto& pTexture : sceneTextures)
        {
            materialTextureTable.push_back(services.descriptorHeap
                                               ->AcquireImage(pTexture->GetImageViewCreateInfo(),
                                                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                                              VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, /*bRing=*/false)
                                               .index);
        }
        // GPU-only: the table is written once at load and never read back, so it does not need a
        // host-visible allocation.
        pMaterialTextureTable = GetRenderResourceManager()->GetStorageBuffer(
            "material texture table", materialTextureTable, /*bAllowReadback=*/false);
        pPerObj = GetPerObjResourceManager()->GetPerObjResource();
        pLightCount = GetRenderResourceManager()->GetResource<UniformBuffer<uint32_t>>(LIGHT_COUNT);
        pLightData = GetRenderResourceManager()->GetResource<StorageBuffer<LightData>>(LIGHT_DATA);

        // The heap fragment stage must not read array-typed struct members (#262), so the host
        // flattens the submesh material indices and the material fields into two scalar-only
        // buffers. Both are GPU-only and written once at load.
        const std::vector<uint32_t> submeshMaterialIndices =
            MakeSubmeshMaterialIndices(GetPerObjResourceManager()->GetPerObjDataCPU());
        const std::vector<PBRMaterial>& materialsCPU = GetMaterialManager()->GetMaterialBufferCPU();
        std::vector<GBufferMaterial> gbufferMaterials;
        gbufferMaterials.reserve(materialsCPU.size());
        for (const PBRMaterial& material : materialsCPU) gbufferMaterials.push_back(MakeGBufferMaterial(material));
        pSubmeshMaterials = GetRenderResourceManager()->GetStorageBuffer(
            "GBUFFER submesh materials", submeshMaterialIndices, /*bAllowReadback=*/false);
        pGBufferMaterials = GetRenderResourceManager()->GetStorageBuffer("GBUFFER materials", gbufferMaterials,
                                                                         /*bAllowReadback=*/false);
        if (pPerObj == nullptr || pSubmeshMaterials == nullptr || pGBufferMaterials == nullptr ||
            pLightCount == nullptr || pLightData == nullptr)
        {
            throw std::runtime_error("helloVulkan: a scene buffer the GBUFFER/LIGHTING nodes need is missing.");
        }
    }

    m_builder.ImportResource(GraphNames::kFont, createInfo.pOverlay->GetFontTexture());
    m_builder.ImportResource(GraphNames::kEnvMap, pEnvMap);
    m_builder.ImportResource(GraphNames::kUIVertices, createInfo.pUIVertices);
    m_builder.ImportResource(GraphNames::kUIIndices, createInfo.pUIIndices);
    m_builder.ImportResource(GraphNames::kSceneVertices, meshResources.m_pVertexBuffer);
    m_builder.ImportResource(GraphNames::kSceneIndices, meshResources.m_pIndexBuffer);
    if (!bMeshletPath)
    {
        m_builder.ImportResource(GraphNames::kPerObjData, pPerObj);
        m_builder.ImportResource(GraphNames::kSubmeshMaterials, pSubmeshMaterials);
        m_builder.ImportResource(GraphNames::kGBufferMaterials, pGBufferMaterials);
        m_builder.ImportResource(GraphNames::kTextureTable, pMaterialTextureTable);
        m_builder.ImportResource(GraphNames::kDrawCommands, pGBufferDrawCommands);
        m_builder.ImportResource(GraphNames::kLightCount, pLightCount);
        m_builder.ImportResource(GraphNames::kLightData, pLightData);
    }
    // Image 0 is only the declaration-time placeholder; every frame re-imports the acquired image.
    m_builder.ImportResource(GraphNames::kPresent, createInfo.pSwapchain->GetImageResource(0));

    // ── The passes, in frame order ───────────────────────────────────────────────────────────
    // Each pass declares the targets it writes and its node; the imports above must come first so
    // every declared use resolves.
    if (bMeshletPath)
    {
        if (createInfo.pCamera == nullptr)
        {
            throw std::runtime_error("helloVulkan: the meshlet path needs the app camera.");
        }
        Camera* pCamera = createInfo.pCamera;
        MeshletVisibilityPassCreateInfo meshletPass{};
        meshletPass.extent = createInfo.sceneExtent;
        meshletPass.pScene = createInfo.pMeshletScene;
        // helloVulkan builds the camera with glm::perspectiveRH_ZO (standard Vulkan [0,1]); the meshlet
        // path consumes reversed-Z.
        meshletPass.cameraProvider = [pCamera](glm::mat4& viewProj, glm::vec3& cameraPosition)
        {
            const glm::mat4 view = pCamera->GetViewMat();
            MeshletVisibility::BuildMeshletCamera(view, pCamera->GetProjMat(), viewProj, cameraPosition);
        };
        // Cut-out node (#48): AlphaMask meshlets need a mask. Without a per-material one the app
        // supplies an opaque 1x1 mask, so cut-out geometry draws as it did before (every texel passes)
        // while the layering itself is in place for a real mask.
        if (createInfo.pMeshletScene->HasAlphaMaskMeshlets() && createInfo.pMeshletAlphaMask == nullptr)
        {
            std::uint8_t kOpaqueWhite[4] = {255, 255, 255, 255};
            m_pMeshletAlphaMaskFallback = std::make_unique<TextureResource>();
            m_pMeshletAlphaMaskFallback->LoadPixels(kOpaqueWhite, 1, 1);
            m_pMeshletAlphaMaskFallback->SetDebugName("MeshletCutoutOpaqueMask");
        }
        meshletPass.pAlphaMask =
            createInfo.pMeshletAlphaMask != nullptr ? createInfo.pMeshletAlphaMask : m_pMeshletAlphaMaskFallback.get();
        meshletPass.alphaMaskSamplerIndex = createInfo.pMeshletAlphaMask != nullptr
                                                ? createInfo.meshletAlphaMaskSampler.index
                                                : createInfo.materialSampler.index;
        AddMeshletVisibilityPass(m_builder, meshletPass);
        AddMeshletResolvePass(m_builder, MeshletResolvePassCreateInfo{.extent = createInfo.sceneExtent,
                                                                      .outputImage = GraphNames::kComposite,
                                                                      .vertexBuffer = GraphNames::kSceneVertices,
                                                                      .indexBuffer = GraphNames::kSceneIndices,
                                                                      .quadIndexCount = quad.m_nIndexCount,
                                                                      .quadIndexOffset = quad.m_nIndexOffset});
        AddUIPass(m_builder,
                  UIPassCreateInfo{.pOverlay = createInfo.pOverlay, .samplerIndex = createInfo.uiSampler.index});
        AddFinalPass(m_builder, FinalPassCreateInfo{.quadIndexCount = quad.m_nIndexCount,
                                                    .quadIndexOffset = quad.m_nIndexOffset,
                                                    .samplerIndex = createInfo.uiSampler.index});
        // AddMeshletResolvePass orders the mesh node before the resolve; wire the rest explicitly.
        m_builder.AddDependency(MeshletResolve::kNode, GraphNames::kUINode);
        m_builder.AddDependency(GraphNames::kUINode, GraphNames::kFinalNode);
    }
    else
    {
        AddGBufferPass(m_builder, GBufferPassCreateInfo{.extent = createInfo.sceneExtent,
                                                        .pCamera = createInfo.pCamera,
                                                        .materialSamplerIndex = createInfo.materialSampler.index,
                                                        .drawCount = gbufferDrawCount});
        AddLightingPass(m_builder, LightingPassCreateInfo{.extent = createInfo.sceneExtent,
                                                          .pCamera = createInfo.pCamera,
                                                          .samplerIndex = createInfo.uiSampler.index,
                                                          .quadIndexCount = quad.m_nIndexCount,
                                                          .quadIndexOffset = quad.m_nIndexOffset});
        AddUIPass(m_builder,
                  UIPassCreateInfo{.pOverlay = createInfo.pOverlay, .samplerIndex = createInfo.uiSampler.index});
        AddFinalPass(m_builder, FinalPassCreateInfo{.quadIndexCount = quad.m_nIndexCount,
                                                    .quadIndexOffset = quad.m_nIndexOffset,
                                                    .samplerIndex = createInfo.uiSampler.index});
        // Ordering is explicit; sharing a resource does not order the nodes by itself.
        m_builder.AddDependency(GraphNames::kGBufferNode, GraphNames::kLightingNode);
        m_builder.AddDependency(GraphNames::kLightingNode, GraphNames::kUINode);
        m_builder.AddDependency(GraphNames::kUINode, GraphNames::kFinalNode);
    }
}

void RenderPipeline::SetTraceSink(std::function<void(RenderGraphTrace)> sink)
{
    m_builder.SetTraceSink(std::move(sink));
}

void RenderPipeline::ImportFrameResources(const RenderPipelineFrameResources& frameResources)
{
    m_builder.ImportResource(GraphNames::kPresent, frameResources.pPresent);
    m_builder.ImportResource(GraphNames::kUIVertices, frameResources.pUIVertices);
    m_builder.ImportResource(GraphNames::kUIIndices, frameResources.pUIIndices);
    m_builder.ImportResource(GraphNames::kEnvMap, frameResources.pEnvMap);
}

void RenderPipeline::Build() { m_builder.Build(); }

void RenderPipeline::Execute(const RenderGraphExecuteInfo& executeInfo) { m_builder.Execute(executeInfo); }

void RenderPipeline::ReleaseCachedDeviceObjects() { m_builder.ReleaseCachedDeviceObjects(); }
