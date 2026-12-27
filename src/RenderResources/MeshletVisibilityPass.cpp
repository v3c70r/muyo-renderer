#include "MeshletVisibilityPass.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <glm/gtc/matrix_access.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "RenderGraph/RenderGraphResources.h"
#include "VkExtFuncsLoader.h"
#include "VkRenderDevice.h"

namespace Muyo
{
glm::mat4 MeshletVisibility::MakeReversedZProjection(const glm::mat4& projection)
{
    // clip.z_rev = clip.w - clip.z_std; only the z row changes, so x/y/w and the off-diagonal terms stay
    // untouched. This turns a standard Vulkan [0,1] projection (near 0, far 1) into reversed-Z.
    glm::mat4 reversed = projection;
    for (int column = 0; column < 4; ++column)
    {
        reversed[column][2] = projection[column][3] - projection[column][2];
    }
    return reversed;
}

glm::vec3 MeshletVisibility::CameraPositionFromView(const glm::mat4& view)
{
    // The view matrix maps world -> view; its inverse's translation column is the world-space eye.
    return glm::vec3(glm::inverse(view)[3]);
}

void MeshletVisibility::BuildMeshletCamera(const glm::mat4& view, const glm::mat4& standardProjection,
                                           glm::mat4& viewProj, glm::vec3& cameraPosition)
{
    viewProj = MakeReversedZProjection(standardProjection) * view;
    cameraPosition = CameraPositionFromView(view);
}

namespace
{
/// Extract world-space inward-facing frustum planes from a reversed-Z [0,1] view-projection.
///
/// Unlike the legacy OpenGL [-1,1] extraction in Camera.h, a reversed-Z [0,1] projection maps near to 1
/// and far to 0: the near half-space is clip.z <= clip.w (row 3 - row 2) and the far half-space is
/// clip.z >= 0 (row 2). This matches the projection the visibility pass and its CPU reference consume.
std::array<glm::vec4, 6> ExtractReversedZFrustumPlanes(const glm::mat4& viewProj)
{
    const glm::vec4 row0 = glm::row(viewProj, 0);
    const glm::vec4 row1 = glm::row(viewProj, 1);
    const glm::vec4 row2 = glm::row(viewProj, 2);
    const glm::vec4 row3 = glm::row(viewProj, 3);
    std::array<glm::vec4, 6> planes = {
        row3 + row0,  // left:   clip.x >= -clip.w
        row3 - row0,  // right:  clip.x <= clip.w
        row3 + row1,  // bottom: clip.y >= -clip.w
        row3 - row1,  // top:    clip.y <= clip.w
        row2,         // far:    clip.z >= 0     (reversed-Z; far is 0)
        row3 - row2,  // near:   clip.z <= clip.w (near is 1)
    };
    for (glm::vec4& plane : planes)
    {
        const float length = glm::length(glm::vec3(plane));
        if (length > 0.0F) plane /= length;
    }
    return planes;
}

[[noreturn]] void Fail(const std::string& message) { throw std::runtime_error("MeshletVisibility: " + message); }

uint32_t RequiredHeapIndex(RenderGraph::RenderGraphNodeContext& context, const char* name,
                           RenderGraph::ResourceUsage usage)
{
    const std::optional<uint32_t> index = context.GetHeapIndex(name, usage);
    if (!index.has_value())
    {
        Fail(std::string("node '") + name + "' has no heap index; the meshlet path needs the descriptor heap");
    }
    return *index;
}

using namespace RenderGraph;

ResourceUse BufferUse(const char* name, ResourceIOType io, ResourceUsage usage)
{
    return ResourceUse{.handle = ResourceHandle(name), .io = io, .usage = usage, .kind = ResourceKind::BUFFER};
}

ResourceUse ImageUse(const char* name, ResourceIOType io, ResourceUsage usage)
{
    return ResourceUse{.handle = ResourceHandle(name), .io = io, .usage = usage, .kind = ResourceKind::IMAGE};
}

/// Reset one indirect draw count to zero ahead of the cull dispatch, as the existing cull node does.
void FillDrawCount(RenderGraphNodeContext& context, const char* name)
{
    const auto* pCount = context.GetResource<IGraphBuffer>(name);
    if (pCount == nullptr) Fail(std::string("the '") + name + "' resource does not resolve as a buffer");
    vkCmdFillBuffer(context.commandBuffer, pCount->buffer(), 0, sizeof(uint32_t), 0);
    VkMemoryBarrier2 fillBarrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    fillBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    fillBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    fillBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    fillBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    VkDependencyInfo fillDependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    fillDependency.memoryBarrierCount = 1;
    fillDependency.pMemoryBarriers = &fillBarrier;
    vkCmdPipelineBarrier2(context.commandBuffer, &fillDependency);
}
}  // namespace

void AddMeshletVisibilityPass(RenderGraphBuilder& builder, const MeshletVisibilityPassCreateInfo& createInfo)
{
    MeshletScene* pScene = createInfo.pScene;
    if (pScene == nullptr)
    {
        Fail("create info has no scene");
    }
    if (!pScene->IsUploaded())
    {
        Fail("the scene's buffers have not been uploaded");
    }
    if (createInfo.extent.width == 0 || createInfo.extent.height == 0)
    {
        Fail("extent must be non-zero");
    }

    const VkRenderDevice* pDevice = GetRendererDevice();
    if (!pDevice->IsMeshShaderEnabled())
    {
        Fail("VK_EXT_mesh_shader meshShader tier is not enabled on this device");
    }
    if (!pDevice->IsDescriptorHeapEnabled())
    {
        Fail("descriptor heap is not enabled on this device");
    }
    const VkPhysicalDeviceMeshShaderPropertiesEXT& meshLimits = pDevice->GetMeshShaderProperties();
    if (meshLimits.maxMeshOutputVertices < MESHLET_MAX_VERTICES ||
        meshLimits.maxMeshOutputPrimitives < MESHLET_MAX_TRIANGLES)
    {
        Fail("device mesh-shader limits cannot hold the compiled 64v/126t meshlet profile");
    }
    const VkPhysicalDeviceDescriptorHeapPropertiesEXT& heapLimits = pDevice->GetDescriptorHeapProperties();
    if (heapLimits.maxPushDataSize < sizeof(MeshletCullPush) || heapLimits.maxPushDataSize < sizeof(MeshletMeshPush) ||
        heapLimits.maxPushDataSize < sizeof(MeshletCutoutPush))
    {
        Fail("device push-data limit " + std::to_string(heapLimits.maxPushDataSize) +
             " bytes cannot hold the meshlet push block");
    }
    if (VkExt::vkCmdDrawMeshTasksIndirectCountEXT == nullptr)
    {
        Fail("vkCmdDrawMeshTasksIndirectCountEXT is not loaded; was VK_EXT_mesh_shader requested?");
    }

    const uint32_t candidateCount = pScene->GetCandidateCount();
    // One command slot per candidate: the cull shader appends at most once per candidate, so the atomic
    // count can never exceed this capacity (and maxDrawCount below matches it).
    const uint32_t commandCapacity = std::max(1U, candidateCount);

    // Cut-out stream (#48): present only when the scene has AlphaMask candidates. A scene without
    // them declares no cut-out resources and no cut-out node, so its graph is unchanged.
    const bool bCutout = pScene->HasAlphaMaskMeshlets();
    uint32_t cutoutCapacity = 0;
    if (bCutout)
    {
        if (createInfo.pAlphaMask == nullptr)
        {
            Fail("the scene has AlphaMask meshlets but the create info has no alpha mask image");
        }
        if (meshLimits.maxMeshOutputVertices < MESHLET_CUTOUT_MAX_VERTICES ||
            meshLimits.maxMeshOutputPrimitives < MESHLET_CUTOUT_MAX_TRIANGLES)
        {
            Fail("device mesh-shader limits cannot hold the " + std::to_string(MESHLET_CUTOUT_MAX_VERTICES) + "v/" +
                 std::to_string(MESHLET_CUTOUT_MAX_TRIANGLES) + "t cut-out profile");
        }
        cutoutCapacity = std::max(1U, pScene->GetCutoutCommandCapacity());
    }

    // Read-only scene inputs, shared by cull and geometry.
    builder.ImportResource(MeshletVisibility::kPositions, pScene->GetPositionsBuffer());
    if (pScene->GetNormalsBuffer() != nullptr)
    {
        builder.ImportResource(MeshletVisibility::kNormals, pScene->GetNormalsBuffer());
    }
    if (bCutout)
    {
        builder.ImportResource(MeshletVisibility::kUvs, pScene->GetUvsBuffer());
        builder.ImportResource(MeshletVisibility::kAlphaMask, createInfo.pAlphaMask,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    builder.ImportResource(MeshletVisibility::kMeshletVertexIndices, pScene->GetMeshletVertexIndicesBuffer());
    builder.ImportResource(MeshletVisibility::kMeshletTriangles, pScene->GetMeshletTrianglesBuffer());
    builder.ImportResource(MeshletVisibility::kMeshletRecords, pScene->GetMeshletRecordsBuffer());
    builder.ImportResource(MeshletVisibility::kCandidates, pScene->GetCandidatesBuffer());
    builder.ImportResource(MeshletVisibility::kInstances, pScene->GetInstancesBuffer());

    // GPU-written command/count/draw-record stream. The cull node declares commands and count as
    // DRAW_COMMAND_BUFFER (a compute-stage shader store through the heap); the mesh node consumes both as
    // INDIRECT_BUFFER and never reads them through a descriptor.
    builder.AddResource(
        MeshletVisibility::kDrawCommands,
        BufferResourceDesc{.count = commandCapacity,
                           .stride = sizeof(VkDrawMeshTasksIndirectCommandEXT),
                           .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           .memoryProperties = GraphMemoryUsage::GpuOnly});
    builder.AddResource(
        MeshletVisibility::kDrawCount,
        BufferResourceDesc{.count = 1,
                           .stride = sizeof(uint32_t),
                           .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           .memoryProperties = GraphMemoryUsage::GpuOnly});
    builder.AddResource(
        MeshletVisibility::kDrawData,
        BufferResourceDesc{.count = commandCapacity,
                           .stride = sizeof(MeshletDrawData),
                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           .memoryProperties = GraphMemoryUsage::GpuOnly});
    if (bCutout)
    {
        builder.AddResource(
            MeshletVisibility::kCutoutDrawCommands,
            BufferResourceDesc{.count = cutoutCapacity,
                               .stride = sizeof(VkDrawMeshTasksIndirectCommandEXT),
                               .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                               .memoryProperties = GraphMemoryUsage::GpuOnly});
        builder.AddResource(
            MeshletVisibility::kCutoutDrawCount,
            BufferResourceDesc{.count = 1,
                               .stride = sizeof(uint32_t),
                               .usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                               .memoryProperties = GraphMemoryUsage::GpuOnly});
        builder.AddResource(
            MeshletVisibility::kCutoutDrawData,
            BufferResourceDesc{.count = cutoutCapacity,
                               .stride = sizeof(MeshletCutoutDrawData),
                               .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                               .memoryProperties = GraphMemoryUsage::GpuOnly});
    }

    builder.AddResource(MeshletVisibility::kVisibilityMeshlet,
                        ImageResourceDesc{.format = VK_FORMAT_R32_UINT,
                                          .extent = createInfo.extent,
                                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT});
    builder.AddResource(MeshletVisibility::kVisibilityTriangle,
                        ImageResourceDesc{.format = VK_FORMAT_R32_UINT,
                                          .extent = createInfo.extent,
                                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT});
    builder.AddResource(MeshletVisibility::kVisibilityDepth,
                        ImageResourceDesc{.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = createInfo.extent,
                                          .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT});

    // Resolve the camera when the nodes execute, not when the pass is declared: the app's camera moves
    // every frame and the graph is built once. Tests that pass only the static fields keep that behavior.
    const auto currentCamera =
        [viewProj = createInfo.viewProj, cameraPosition = createInfo.cameraPosition,
         provider = createInfo.cameraProvider](glm::mat4& outViewProj, glm::vec3& outCameraPosition)
    {
        if (provider)
        {
            provider(outViewProj, outCameraPosition);
            return;
        }
        outViewProj = viewProj;
        outCameraPosition = cameraPosition;
    };

    // ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ Dynamic-stream upload (#49)
    // ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬
    // A COPY node lands this frame's queued ranges in the scene buffers. The graph orders it before the
    // cull (records) and before both geometry nodes (positions, normals) through the dependencies below,
    // and barriers the transfer writes against the shader reads.
    const std::vector<MeshletScene::DynamicStreamView> dynamicStreams = pScene->GetDynamicStreams();
    if (!dynamicStreams.empty())
    {
        std::vector<ResourceUse> uses;
        for (const MeshletScene::DynamicStreamView& stream : dynamicStreams)
        {
            builder.ImportResource(stream.stagingName, stream.pStaging);
            uses.push_back(BufferUse(stream.stagingName, ResourceIOType::READ, ResourceUsage::TRANSFER_SOURCE));
            uses.push_back(BufferUse(stream.deviceName, ResourceIOType::TRANSFER_WRITE, ResourceUsage::TRANSFER_DEST));
        }
        builder.AddNode(RenderGraphNodeCreateInfo{
            .nodeName = MeshletVisibility::kUploadNode,
            .queueType = QueueType::COPY,
            .resourceUses = std::move(uses),
            .execute = [pScene](RenderGraphNodeContext& context) { pScene->RecordUploads(context.commandBuffer); }});
        // The normals stream has no reader in this pass yet (a consumer resolve binds it); declare a
        // TRANSFER write only, which the graph accepts for an imported buffer.
    }

    RenderGraphNodeCreateInfo cull{};
    cull.nodeName = MeshletVisibility::kCullNode;
    cull.queueType = QueueType::COMPUTE;
    cull.resourceUses = {
        BufferUse(MeshletVisibility::kCandidates, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kInstances, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletRecords, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kDrawCommands, ResourceIOType::WRITE, ResourceUsage::DRAW_COMMAND_BUFFER),
        BufferUse(MeshletVisibility::kDrawCount, ResourceIOType::READ_WRITE, ResourceUsage::DRAW_COMMAND_BUFFER),
        BufferUse(MeshletVisibility::kDrawData, ResourceIOType::WRITE, ResourceUsage::STORAGE_BUFFER),
    };
    if (bCutout)
    {
        cull.resourceUses.push_back(BufferUse(MeshletVisibility::kCutoutDrawCommands, ResourceIOType::WRITE,
                                              ResourceUsage::DRAW_COMMAND_BUFFER));
        cull.resourceUses.push_back(BufferUse(MeshletVisibility::kCutoutDrawCount, ResourceIOType::READ_WRITE,
                                              ResourceUsage::DRAW_COMMAND_BUFFER));
        cull.resourceUses.push_back(
            BufferUse(MeshletVisibility::kCutoutDrawData, ResourceIOType::WRITE, ResourceUsage::STORAGE_BUFFER));
    }
    cull.shaderNames = {"meshletCull.comp.heap"};
    cull.execute = [currentCamera, candidateCount, commandCapacity, cutoutCapacity](RenderGraphNodeContext& context)
    {
        FillDrawCount(context, MeshletVisibility::kDrawCount);
        if (cutoutCapacity > 0) FillDrawCount(context, MeshletVisibility::kCutoutDrawCount);

        glm::mat4 viewProj{};
        glm::vec3 cameraPosition{};
        currentCamera(viewProj, cameraPosition);
        const std::array<glm::vec4, 6> frustumPlanes = ExtractReversedZFrustumPlanes(viewProj);

        MeshletCullPush push{};
        for (size_t plane = 0; plane < frustumPlanes.size(); ++plane) push.frustumPlanes[plane] = frustumPlanes[plane];
        push.cameraPosition = glm::vec4(cameraPosition, 1.0F);
        push.candidates =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kCandidates, ResourceUsage::STORAGE_BUFFER), 0);
        push.instances =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kInstances, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshlets =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kMeshletRecords, ResourceUsage::STORAGE_BUFFER), 0);
        push.commands = GPU_UINT2(
            RequiredHeapIndex(context, MeshletVisibility::kDrawCommands, ResourceUsage::DRAW_COMMAND_BUFFER), 0);
        push.count =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kDrawCount, ResourceUsage::DRAW_COMMAND_BUFFER), 0);
        push.drawData =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kDrawData, ResourceUsage::STORAGE_BUFFER), 0);
        push.candidateCount = candidateCount;
        push.maxCommands = commandCapacity;
        if (cutoutCapacity > 0)
        {
            push.cutoutCommands = GPU_UINT2(
                RequiredHeapIndex(context, MeshletVisibility::kCutoutDrawCommands, ResourceUsage::DRAW_COMMAND_BUFFER),
                0);
            push.cutoutCount = GPU_UINT2(
                RequiredHeapIndex(context, MeshletVisibility::kCutoutDrawCount, ResourceUsage::DRAW_COMMAND_BUFFER), 0);
            push.cutoutDrawData = GPU_UINT2(
                RequiredHeapIndex(context, MeshletVisibility::kCutoutDrawData, ResourceUsage::STORAGE_BUFFER), 0);
        }
        push.cutoutMaxCommands = cutoutCapacity;
        context.PushData(0, std::as_bytes(std::span{&push, 1}));
        if (candidateCount == 0) return;

        constexpr uint32_t kThreads = 256;
        const uint32_t groupCount = candidateCount / kThreads + (candidateCount % kThreads != 0 ? 1u : 0u);
        vkCmdDispatch(context.commandBuffer, groupCount, 1, 1);
    };

    RenderGraphNodeCreateInfo mesh{};
    mesh.nodeName = MeshletVisibility::kMeshNode;
    mesh.queueType = QueueType::GRAPHICS;
    mesh.resourceUses = {
        BufferUse(MeshletVisibility::kPositions, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletVertexIndices, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletTriangles, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletRecords, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kInstances, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kDrawData, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kDrawCommands, ResourceIOType::READ, ResourceUsage::INDIRECT_BUFFER),
        BufferUse(MeshletVisibility::kDrawCount, ResourceIOType::READ, ResourceUsage::INDIRECT_BUFFER),
        ImageUse(MeshletVisibility::kVisibilityMeshlet, ResourceIOType::WRITE, ResourceUsage::COLOR_ATTACHMENT),
        ImageUse(MeshletVisibility::kVisibilityTriangle, ResourceIOType::WRITE, ResourceUsage::COLOR_ATTACHMENT),
        ImageUse(MeshletVisibility::kVisibilityDepth, ResourceIOType::WRITE, ResourceUsage::DEPTH_STENCIL_ATTACHMENT),
    };
    mesh.shaderNames = {"meshletVisibility.mesh.heap", "meshletVisibility.frag"};
    mesh.psoDesc = {
        // Whole-meshlet normal-cone culling happens in the cull node; individual back-facing triangles
        // inside a surviving meshlet still rasterise until a per-triangle pass owns that decision.
        .rasterState = {.cullMode = CullMode::NONE},
        .depthStencilState = {.depthTestEnable = true,
                              .depthWriteEnable = true,
                              .depthCompare = CompareOp::GREATER,
                              .stencilEnable = false},
        .blendState = {.attachmentCount = 2,
                       .attachments = {{{.blendEnable = false,
                                         .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT},
                                        {.blendEnable = false,
                                         .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT}}}},
    };
    VkClearValue meshletClear{};
    meshletClear.color.uint32[0] = MESHLET_VISIBILITY_BACKGROUND;
    meshletClear.color.uint32[1] = MESHLET_VISIBILITY_BACKGROUND;
    meshletClear.color.uint32[2] = MESHLET_VISIBILITY_BACKGROUND;
    meshletClear.color.uint32[3] = MESHLET_VISIBILITY_BACKGROUND;
    mesh.attachmentClearValues = {meshletClear, meshletClear};
    mesh.depthStencilClearValue = VkClearDepthStencilValue{.depth = 0.0F, .stencil = 0};
    mesh.execute = [currentCamera, candidateCount](RenderGraphNodeContext& context)
    {
        glm::mat4 viewProj{};
        glm::vec3 cameraPosition{};
        currentCamera(viewProj, cameraPosition);
        static_cast<void>(cameraPosition);

        MeshletMeshPush push{};
        push.viewProj = viewProj;
        push.drawData =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kDrawData, ResourceUsage::STORAGE_BUFFER), 0);
        push.instances =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kInstances, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshlets =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kMeshletRecords, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshletVertexIndices = GPU_UINT2(
            RequiredHeapIndex(context, MeshletVisibility::kMeshletVertexIndices, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshletTriangles = GPU_UINT2(
            RequiredHeapIndex(context, MeshletVisibility::kMeshletTriangles, ResourceUsage::STORAGE_BUFFER), 0);
        push.positions =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kPositions, ResourceUsage::STORAGE_BUFFER), 0);
        context.PushData(0, std::as_bytes(std::span{&push, 1}));
        if (candidateCount == 0) return;

        const auto* pCommands = context.GetResource<IGraphBuffer>(MeshletVisibility::kDrawCommands);
        const auto* pCount = context.GetResource<IGraphBuffer>(MeshletVisibility::kDrawCount);
        if (pCommands == nullptr || pCount == nullptr) Fail("the meshlet indirect buffers do not resolve as buffers");
        if (VkExt::vkCmdDrawMeshTasksIndirectCountEXT == nullptr)
        {
            Fail("vkCmdDrawMeshTasksIndirectCountEXT is not loaded; was VK_EXT_mesh_shader requested?");
        }

        VkExt::vkCmdDrawMeshTasksIndirectCountEXT(context.commandBuffer, pCommands->buffer(), 0, pCount->buffer(), 0,
                                                  candidateCount, sizeof(VkDrawMeshTasksIndirectCommandEXT));
    };

    builder.AddNode(cull);
    builder.AddNode(mesh);
    builder.AddDependency(MeshletVisibility::kCullNode, MeshletVisibility::kMeshNode);
    if (!dynamicStreams.empty())
    {
        builder.AddDependency(MeshletVisibility::kUploadNode, MeshletVisibility::kCullNode);
        builder.AddDependency(MeshletVisibility::kUploadNode, MeshletVisibility::kMeshNode);
    }

    if (!bCutout) return;

    // ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ Cut-out node (#48)
    // ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬ÃƒÂ¢Ã¢â‚¬ÂÃ¢â€šÂ¬
    // Draws the AlphaMask stream after the opaque node into the same targets. The attachments are
    // READ_WRITE here, which makes the graph LOAD what the opaque node wrote instead of clearing; a
    // discarded fragment never reaches the depth test, so the stored candidate is the nearest
    // alpha-passing fragment.
    RenderGraphNodeCreateInfo cutout{};
    cutout.nodeName = MeshletVisibility::kCutoutNode;
    cutout.queueType = QueueType::GRAPHICS;
    cutout.resourceUses = {
        BufferUse(MeshletVisibility::kPositions, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kUvs, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletVertexIndices, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletTriangles, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kMeshletRecords, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kInstances, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kCutoutDrawData, ResourceIOType::READ, ResourceUsage::STORAGE_BUFFER),
        BufferUse(MeshletVisibility::kCutoutDrawCommands, ResourceIOType::READ, ResourceUsage::INDIRECT_BUFFER),
        BufferUse(MeshletVisibility::kCutoutDrawCount, ResourceIOType::READ, ResourceUsage::INDIRECT_BUFFER),
        ImageUse(MeshletVisibility::kAlphaMask, ResourceIOType::READ, ResourceUsage::SAMPLED),
        // WRITE, not READ_WRITE: blending is off, so a depth-tested cut-out draw only writes colour, and
        // the graph LOADs anyway because the opaque node already wrote these attachments.
        ImageUse(MeshletVisibility::kVisibilityMeshlet, ResourceIOType::WRITE, ResourceUsage::COLOR_ATTACHMENT),
        ImageUse(MeshletVisibility::kVisibilityTriangle, ResourceIOType::WRITE, ResourceUsage::COLOR_ATTACHMENT),
        // Depth is declared WRITE, not READ_WRITE: the graph has no READ_WRITE policy for a depth
        // attachment, and it LOADs anyway because the opaque node already wrote this attachment in
        // the same execution ("clear only a pure first write"). The depth test's reads of that
        // content are covered by the mesh -> cut-out dependency at the same fragment-test stages;
        // a READ_WRITE depth policy in Muyo would make the barrier's access mask say so explicitly.
        ImageUse(MeshletVisibility::kVisibilityDepth, ResourceIOType::WRITE, ResourceUsage::DEPTH_STENCIL_ATTACHMENT),
    };
    cutout.shaderNames = {"meshletCutout.mesh.heap", "meshletCutout.frag.heap"};
    cutout.psoDesc = {
        // Tree cards are double-sided: no back-face culling here either.
        .rasterState = {.cullMode = CullMode::NONE},
        .depthStencilState = {.depthTestEnable = true,
                              .depthWriteEnable = true,
                              .depthCompare = CompareOp::GREATER,
                              .stencilEnable = false},
        .blendState = {.attachmentCount = 2,
                       .attachments = {{{.blendEnable = false,
                                         .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT},
                                        {.blendEnable = false,
                                         .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT}}}},
    };
    cutout.execute = [currentCamera, cutoutCapacity, samplerIndex = createInfo.alphaMaskSamplerIndex,
                      cutoff = createInfo.alphaMaskCutoff](RenderGraphNodeContext& context)
    {
        glm::mat4 viewProj{};
        glm::vec3 cameraPosition{};
        currentCamera(viewProj, cameraPosition);
        static_cast<void>(cameraPosition);

        MeshletCutoutPush push{};
        push.viewProj = viewProj;
        push.cutoutDrawData =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kCutoutDrawData, ResourceUsage::STORAGE_BUFFER), 0);
        push.instances =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kInstances, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshlets =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kMeshletRecords, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshletVertexIndices = GPU_UINT2(
            RequiredHeapIndex(context, MeshletVisibility::kMeshletVertexIndices, ResourceUsage::STORAGE_BUFFER), 0);
        push.meshletTriangles = GPU_UINT2(
            RequiredHeapIndex(context, MeshletVisibility::kMeshletTriangles, ResourceUsage::STORAGE_BUFFER), 0);
        push.positions =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kPositions, ResourceUsage::STORAGE_BUFFER), 0);
        push.uvs = GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kUvs, ResourceUsage::STORAGE_BUFFER), 0);
        push.alphaMask =
            GPU_UINT2(RequiredHeapIndex(context, MeshletVisibility::kAlphaMask, ResourceUsage::SAMPLED), 0);
        push.alphaSampler = GPU_UINT2(samplerIndex, 0);
        push.alphaCutoff = cutoff;
        context.PushData(0, std::as_bytes(std::span{&push, 1}));

        const auto* pCommands = context.GetResource<IGraphBuffer>(MeshletVisibility::kCutoutDrawCommands);
        const auto* pCount = context.GetResource<IGraphBuffer>(MeshletVisibility::kCutoutDrawCount);
        if (pCommands == nullptr || pCount == nullptr) Fail("the cut-out indirect buffers do not resolve as buffers");
        VkExt::vkCmdDrawMeshTasksIndirectCountEXT(context.commandBuffer, pCommands->buffer(), 0, pCount->buffer(), 0,
                                                  cutoutCapacity, sizeof(VkDrawMeshTasksIndirectCommandEXT));
    };
    builder.AddNode(cutout);
    builder.AddDependency(MeshletVisibility::kCullNode, MeshletVisibility::kCutoutNode);
    builder.AddDependency(MeshletVisibility::kMeshNode, MeshletVisibility::kCutoutNode);
}
}  // namespace Muyo
