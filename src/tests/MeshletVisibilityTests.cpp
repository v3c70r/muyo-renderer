// GPU-driven meshlet visibility tests (#34, Muyo M1).
//
// The first slice builds the GPU input stream from loaded `.muyomesh` packages, culls candidate
// (instance, meshlet) pairs on the GPU with the same sphere/frustum and normal-cone math as a CPU
// reference, and rasterises the surviving meshlets through a mesh+fragment pipeline into two R32_UINT
// ID targets and a D32 reversed-Z depth target. These tests compare the GPU culling set, IDs and depth
// against that CPU reference, then exercise the debug resolve and the per-execution camera provider that
// the app uses to follow a moving camera.

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_access.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Geometry.h"
#include "GraphicsTestEnv.h"
#include "MeshPackage.h"
#include "MeshVertex.h"
#include "MeshletCompiler.h"
#include "MeshletResolvePass.h"
#include "MeshletScene.h"
#include "MeshletSceneLoader.h"
#include "MeshletVisibilityPass.h"
#include "RenderGraph/RenderGraphBuilder.h"
#include "RenderGraph/RenderGraphResources.h"
#include "RenderResourceManager.h"
#include "Scene.h"
#include "SceneImporter.h"
#include "VkMemoryAllocator.h"
#include "VkRenderDevice.h"

using namespace Muyo;
using namespace Muyo::RenderGraph;
using Catch::Matchers::ContainsSubstring;

namespace
{
constexpr uint32_t kExtent = 64;

struct TestTriangle
{
    glm::vec3 v0;
    glm::vec3 v1;
    glm::vec3 v2;
};

struct TestMeshlet
{
    std::vector<TestTriangle> triangles;
};

struct TestMesh
{
    std::vector<TestMeshlet> meshlets;
    uint32_t materialIndex = 0;
    uint32_t flags = 0;
};

TestMeshlet MakeTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c) { return TestMeshlet{{TestTriangle{a, b, c}}}; }

TestMeshlet MakeQuad(float centerX, float centerY, float halfExtent, float z)
{
    const float x0 = centerX - halfExtent;
    const float x1 = centerX + halfExtent;
    const float y0 = centerY - halfExtent;
    const float y1 = centerY + halfExtent;
    TestMeshlet meshlet;
    meshlet.triangles = {
        TestTriangle{{x0, y0, z}, {x1, y0, z}, {x0, y1, z}},
        TestTriangle{{x1, y0, z}, {x1, y1, z}, {x0, y1, z}},
    };
    return meshlet;
}

/// A `cells x cells` quad grid in the XY plane at z = 0. Seven cells give the 64-vertex / 98-triangle
/// maximum-profile meshlet, which exercises the mesh shader's multi-iteration vertex and triangle loops.
TestMeshlet MakeGrid(float halfExtent, uint32_t cells)
{
    TestMeshlet meshlet;
    meshlet.triangles.reserve(static_cast<size_t>(cells) * cells * 2);
    for (uint32_t y = 0; y < cells; ++y)
    {
        for (uint32_t x = 0; x < cells; ++x)
        {
            const float x0 = -halfExtent + static_cast<float>(x) * (2.0F * halfExtent / static_cast<float>(cells));
            const float x1 = -halfExtent + static_cast<float>(x + 1) * (2.0F * halfExtent / static_cast<float>(cells));
            const float y0 = -halfExtent + static_cast<float>(y) * (2.0F * halfExtent / static_cast<float>(cells));
            const float y1 = -halfExtent + static_cast<float>(y + 1) * (2.0F * halfExtent / static_cast<float>(cells));
            meshlet.triangles.push_back(TestTriangle{{x0, y0, 0.0F}, {x1, y0, 0.0F}, {x0, y1, 0.0F}});
            meshlet.triangles.push_back(TestTriangle{{x1, y0, 0.0F}, {x1, y1, 0.0F}, {x0, y1, 0.0F}});
        }
    }
    return meshlet;
}

/// Build a validated package whose meshlets are explicit triangles. It is serialised and parsed through
/// the real loader so the test consumes the same v1 file representation as the app will.
Assets::MeshPackage BuildPackage(const std::vector<TestMesh>& meshes)
{
    Assets::MeshPackage package{};
    package.header.meshletMaxVertices = MESHLET_MAX_VERTICES;
    package.header.meshletMaxTriangles = MESHLET_MAX_TRIANGLES;
    package.header.builderFlags = 0;  // Flexible, optimize level 0
    uint32_t materialCount = 1;
    for (const TestMesh& mesh : meshes) materialCount = std::max(materialCount, mesh.materialIndex + 1);
    package.header.materialCount = materialCount;

    for (size_t meshIndex = 0; meshIndex < meshes.size(); ++meshIndex)
    {
        const TestMesh& sourceMesh = meshes[meshIndex];
        if (sourceMesh.meshlets.empty()) throw std::runtime_error("Test mesh has no meshlets");

        Assets::MeshRecord meshRecord{};
        meshRecord.firstIndex = static_cast<uint32_t>(package.indices.size());
        meshRecord.vertexOffset = static_cast<uint32_t>(package.vertices.size());
        meshRecord.meshletOffset = static_cast<uint32_t>(package.meshlets.size());
        meshRecord.materialIndex = sourceMesh.materialIndex;
        meshRecord.flags = sourceMesh.flags;
        meshRecord.sourceMeshIndex = static_cast<uint32_t>(meshIndex);
        meshRecord.sourcePrimitiveIndex = 0;

        glm::vec3 meshMin(std::numeric_limits<float>::max());
        glm::vec3 meshMax(std::numeric_limits<float>::lowest());

        for (const TestMeshlet& sourceMeshlet : sourceMesh.meshlets)
        {
            if (sourceMeshlet.triangles.empty()) throw std::runtime_error("Test meshlet has no triangles");

            Assets::MeshletRecord meshletRecord{};
            meshletRecord.vertexOffset = static_cast<uint32_t>(package.meshletVertexIndices.size());
            meshletRecord.triangleOffset = static_cast<uint32_t>(package.meshletTriangles.size());
            meshletRecord.meshIndex = static_cast<uint32_t>(meshIndex);
            meshletRecord.materialIndex = sourceMesh.materialIndex;
            meshletRecord.flags = sourceMesh.flags;

            std::vector<glm::vec3> positions;
            positions.reserve(sourceMeshlet.triangles.size() * 3);
            std::vector<uint32_t> globalVertices;
            globalVertices.reserve(sourceMeshlet.triangles.size() * 3);
            glm::vec3 normalSum(0.0F);

            for (const TestTriangle& triangle : sourceMeshlet.triangles)
            {
                const glm::vec3 faceNormal = glm::cross(triangle.v1 - triangle.v0, triangle.v2 - triangle.v0);
                if (glm::length(faceNormal) <= 1e-8F) throw std::runtime_error("Test triangle is degenerate");
                const glm::vec3 unitNormal = glm::normalize(faceNormal);
                normalSum += unitNormal;

                const std::array<glm::vec3, 3> vertices = {triangle.v0, triangle.v1, triangle.v2};
                for (const glm::vec3& position : vertices)
                {
                    // Share vertices within one meshlet, as the meshoptimizer compiler does, so the
                    // shader's local-index path is exercised with non-sequential triangle indices.
                    uint32_t localVertex = 0;
                    for (; localVertex < positions.size(); ++localVertex)
                    {
                        if (positions[localVertex].x == position.x && positions[localVertex].y == position.y &&
                            positions[localVertex].z == position.z)
                        {
                            break;
                        }
                    }
                    if (localVertex == positions.size())
                    {
                        const uint32_t globalVertex = static_cast<uint32_t>(package.vertices.size());
                        Assets::MeshPackageVertex vertex{};
                        vertex.position[0] = position.x;
                        vertex.position[1] = position.y;
                        vertex.position[2] = position.z;
                        vertex.normal[0] = unitNormal.x;
                        vertex.normal[1] = unitNormal.y;
                        vertex.normal[2] = unitNormal.z;
                        vertex.color[0] = vertex.color[1] = vertex.color[2] = vertex.color[3] = 1.0F;
                        package.vertices.push_back(vertex);
                        package.meshletVertexIndices.push_back(globalVertex);
                        positions.push_back(position);
                        globalVertices.push_back(globalVertex);
                        meshMin = glm::min(meshMin, position);
                        meshMax = glm::max(meshMax, position);
                    }
                    package.indices.push_back(globalVertices[localVertex]);
                    package.meshletTriangles.push_back(static_cast<std::uint8_t>(localVertex));
                }
                meshletRecord.triangleCount += 1;
            }
            meshletRecord.vertexCount = static_cast<uint32_t>(positions.size());

            if (meshletRecord.vertexCount > MESHLET_MAX_VERTICES || meshletRecord.triangleCount > MESHLET_MAX_TRIANGLES)
            {
                throw std::runtime_error("Test meshlet exceeds the compiled profile");
            }

            glm::vec3 center(0.0F);
            for (const glm::vec3& position : positions) center += position;
            center /= static_cast<float>(positions.size());
            float radius = 0.0F;
            for (const glm::vec3& position : positions) radius = std::max(radius, glm::length(position - center));
            const float normalLength = glm::length(normalSum);
            const glm::vec3 coneAxis = normalLength > 0.0F ? normalSum / normalLength : glm::vec3(0.0F, 0.0F, 1.0F);

            meshletRecord.bounds.center[0] = center.x;
            meshletRecord.bounds.center[1] = center.y;
            meshletRecord.bounds.center[2] = center.z;
            meshletRecord.bounds.radius = radius;
            meshletRecord.bounds.coneApex[0] = center.x;
            meshletRecord.bounds.coneApex[1] = center.y;
            meshletRecord.bounds.coneApex[2] = center.z;
            meshletRecord.bounds.coneAxis[0] = coneAxis.x;
            meshletRecord.bounds.coneAxis[1] = coneAxis.y;
            meshletRecord.bounds.coneAxis[2] = coneAxis.z;
            meshletRecord.bounds.coneCutoff = 0.5F;
            package.meshlets.push_back(meshletRecord);
        }

        meshRecord.indexCount = static_cast<uint32_t>(package.indices.size()) - meshRecord.firstIndex;
        meshRecord.vertexCount = static_cast<uint32_t>(package.vertices.size()) - meshRecord.vertexOffset;
        meshRecord.meshletCount = static_cast<uint32_t>(package.meshlets.size()) - meshRecord.meshletOffset;
        meshRecord.bounds.min[0] = meshMin.x;
        meshRecord.bounds.min[1] = meshMin.y;
        meshRecord.bounds.min[2] = meshMin.z;
        meshRecord.bounds.max[0] = meshMax.x;
        meshRecord.bounds.max[1] = meshMax.y;
        meshRecord.bounds.max[2] = meshMax.z;
        package.meshes.push_back(meshRecord);
    }

    return Assets::ParseMeshPackage(Assets::SerializeMeshPackage(package));
}

struct TestCamera
{
    glm::mat4 view{1.0F};
    glm::mat4 projection{1.0F};
    glm::mat4 viewProjection{1.0F};
    glm::vec3 eye{0.0F};
};

/// Reversed-Z [0,1] projection: near maps to 1, far maps to 0.
glm::mat4 ReversedZProjection(float fovYRadians, float aspect, float nearPlane, float farPlane)
{
    const float f = 1.0F / std::tan(fovYRadians * 0.5F);
    glm::mat4 projection(0.0F);
    projection[0][0] = f / aspect;
    projection[1][1] = f;
    projection[2][2] = nearPlane / (farPlane - nearPlane);
    projection[3][2] = nearPlane * farPlane / (farPlane - nearPlane);
    projection[2][3] = -1.0F;
    return projection;
}

TestCamera MakeCamera(glm::vec3 eye, glm::vec3 target, glm::vec3 up = glm::vec3(0.0F, 1.0F, 0.0F),
                      float nearPlane = 0.5F, float farPlane = 20.0F)
{
    TestCamera camera;
    camera.eye = eye;
    camera.view = glm::lookAt(eye, target, up);
    camera.projection = ReversedZProjection(glm::radians(60.0F), 1.0F, nearPlane, farPlane);
    camera.viewProjection = camera.projection * camera.view;
    return camera;
}

/// Camera built the way helloVulkan builds it: glm::perspectiveRH_ZO (the standard Vulkan [0,1]
/// projection) and a lookAt view. The pass's reversed-Z view-projection and eye are composed with
/// BuildMeshletCamera, the same helper RenderPipeline's provider calls.
TestCamera MakeAppCamera(glm::vec3 eye, glm::vec3 target, glm::vec3 up = glm::vec3(0.0F, 1.0F, 0.0F),
                         float nearPlane = 0.5F, float farPlane = 20.0F)
{
    TestCamera camera;
    camera.eye = eye;
    camera.view = glm::lookAt(eye, target, up);
    camera.projection = glm::perspectiveRH_ZO(glm::radians(60.0F), 1.0F, nearPlane, farPlane);
    MeshletVisibility::BuildMeshletCamera(camera.view, camera.projection, camera.viewProjection, camera.eye);
    return camera;
}

std::array<glm::vec4, 6> ExtractReversedZPlanes(const glm::mat4& viewProjection)
{
    const glm::vec4 row0 = glm::row(viewProjection, 0);
    const glm::vec4 row1 = glm::row(viewProjection, 1);
    const glm::vec4 row2 = glm::row(viewProjection, 2);
    const glm::vec4 row3 = glm::row(viewProjection, 3);
    std::array<glm::vec4, 6> planes = {
        row3 + row0, row3 - row0, row3 + row1, row3 - row1, row2, row3 - row2,
    };
    for (glm::vec4& plane : planes)
    {
        const float length = glm::length(glm::vec3(plane));
        if (length > 0.0F) plane /= length;
    }
    return planes;
}

using VisiblePair = std::pair<uint32_t, uint32_t>;  // (meshlet, instance)

/// CPU reference for the culling shader's sphere/frustum + perspective normal-cone test.
std::vector<VisiblePair> CpuCull(const MeshletScene& scene, const TestCamera& camera)
{
    const auto& candidates = scene.GetCpuCandidates();
    const auto& meshlets = scene.GetCpuMeshlets();
    const auto& instances = scene.GetCpuInstances();
    const std::array<glm::vec4, 6> planes = ExtractReversedZPlanes(camera.viewProjection);

    std::vector<VisiblePair> visible;
    for (const MeshletDrawData& candidate : candidates)
    {
        const MeshletGpuRecord& meshlet = meshlets[candidate.meshletIndex];
        const glm::mat4& world = instances[candidate.instanceIndex].world;

        const glm::vec3 column0 = glm::vec3(world[0]);
        const glm::vec3 column1 = glm::vec3(world[1]);
        const glm::vec3 column2 = glm::vec3(world[2]);
        const float length0 = glm::length(column0);
        const float length1 = glm::length(column1);
        const float length2 = glm::length(column2);
        constexpr float kTransformTolerance = 1e-4F;
        const bool bOrthogonal = std::abs(glm::dot(column0, column1)) <= kTransformTolerance * length0 * length1 &&
                                 std::abs(glm::dot(column0, column2)) <= kTransformTolerance * length0 * length2 &&
                                 std::abs(glm::dot(column1, column2)) <= kTransformTolerance * length1 * length2;
        const float maxLength = std::max({length0, length1, length2});
        const float radiusScale =
            bOrthogonal ? maxLength : std::sqrt(length0 * length0 + length1 * length1 + length2 * length2);
        const glm::vec3 worldCenter = glm::vec3(world * glm::vec4(glm::vec3(meshlet.sphere), 1.0F));
        const float worldRadius = meshlet.sphere.w * radiusScale;
        bool bVisible = true;
        for (const glm::vec4& plane : planes)
        {
            if (glm::dot(glm::vec3(plane), worldCenter) + plane.w < -worldRadius)
            {
                bVisible = false;
                break;
            }
        }

        const bool bSimilarity = bOrthogonal && length0 > 0.0F &&
                                 std::abs(length0 - length1) <= kTransformTolerance * maxLength &&
                                 std::abs(length0 - length2) <= kTransformTolerance * maxLength;
        if (bVisible && (meshlet.info.z & MESHLET_FLAG_DOUBLE_SIDED) == 0 && bSimilarity)
        {
            const glm::vec3 localAxis = glm::vec3(meshlet.coneAxis);
            const glm::vec3 worldAxisRaw = glm::cross(column1, column2) * localAxis.x +
                                           glm::cross(column2, column0) * localAxis.y +
                                           glm::cross(column0, column1) * localAxis.z;
            const float axisLength = glm::length(worldAxisRaw);
            if (axisLength > 0.0F)
            {
                const glm::vec3 worldAxis = worldAxisRaw / axisLength;
                const glm::vec3 worldApex = glm::vec3(world * glm::vec4(glm::vec3(meshlet.coneApex), 1.0F));
                const glm::vec3 toApexRaw = worldApex - camera.eye;
                const float apexDistance = glm::length(toApexRaw);
                if (apexDistance > 0.0F && glm::dot(toApexRaw / apexDistance, worldAxis) >= meshlet.coneApex.w)
                {
                    bVisible = false;
                }
            }
        }

        if (bVisible) visible.emplace_back(candidate.meshletIndex, candidate.instanceIndex);
    }
    std::sort(visible.begin(), visible.end());
    return visible;
}

template <class T>
std::vector<T> ReadBuffer(const IGraphBuffer* pBuffer, size_t count)
{
    std::vector<T> result(count);
    if (count == 0 || pBuffer == nullptr) return result;
    BufferResource readback(VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, count * sizeof(T));
    GetRendererDevice()->ExecuteImmediateCommand(
        [&](VkCommandBuffer commandBuffer)
        {
            VkBufferCopy copyRegion{};
            copyRegion.size = count * sizeof(T);
            vkCmdCopyBuffer(commandBuffer, pBuffer->buffer(), readback.buffer(), 1, &copyRegion);
        });
    void* pData = readback.Map();
    std::memcpy(result.data(), pData, count * sizeof(T));
    readback.Unmap();
    return result;
}

std::vector<uint32_t> ReadR32Image(const IGraphImage* pImage, uint32_t width, uint32_t height)
{
    if (pImage == nullptr) throw std::runtime_error("Visibility image did not resolve");
    const size_t bytes = static_cast<size_t>(width) * height * sizeof(uint32_t);
    BufferResource readback(VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, bytes);
    GetRendererDevice()->ExecuteImmediateCommand(
        [&](VkCommandBuffer commandBuffer)
        {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.image = pImage->getImage();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(commandBuffer, &dependency);

            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(commandBuffer, pImage->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   readback.buffer(), 1, &region);
        });
    std::vector<uint32_t> result(static_cast<size_t>(width) * height);
    std::memcpy(result.data(), readback.Map(), bytes);
    readback.Unmap();
    return result;
}

std::vector<float> ReadDepthImage(const IGraphImage* pImage, uint32_t width, uint32_t height)
{
    if (pImage == nullptr) throw std::runtime_error("Depth image did not resolve");
    const size_t bytes = static_cast<size_t>(width) * height * sizeof(float);
    BufferResource readback(VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, bytes);
    GetRendererDevice()->ExecuteImmediateCommand(
        [&](VkCommandBuffer commandBuffer)
        {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask =
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.image = pImage->getImage();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(commandBuffer, &dependency);

            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            region.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(commandBuffer, pImage->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   readback.buffer(), 1, &region);
        });
    std::vector<float> result(static_cast<size_t>(width) * height);
    std::memcpy(result.data(), readback.Map(), bytes);
    readback.Unmap();
    return result;
}

struct RunResult
{
    uint32_t count = 0;
    std::vector<MeshletDrawData> drawData;
    std::vector<uint32_t> meshletIds;
    std::vector<uint32_t> topologies;
    std::vector<float> depth;
};

RunResult ReadRunResult(RenderGraphBuilder& builder, bool bReadImages)
{
    const auto* pCount = dynamic_cast<const IGraphBuffer*>(builder.ResolveResource(MeshletVisibility::kDrawCount));
    if (pCount == nullptr) throw std::runtime_error("Meshlet draw count did not resolve");
    RunResult result;
    result.count = ReadBuffer<uint32_t>(pCount, 1)[0];
    const auto* pDrawData = dynamic_cast<const IGraphBuffer*>(builder.ResolveResource(MeshletVisibility::kDrawData));
    if (pDrawData == nullptr) throw std::runtime_error("Meshlet draw data did not resolve");
    result.drawData = ReadBuffer<MeshletDrawData>(pDrawData, result.count);
    if (bReadImages)
    {
        result.meshletIds = ReadR32Image(
            dynamic_cast<const IGraphImage*>(builder.ResolveResource(MeshletVisibility::kVisibilityMeshlet)), kExtent,
            kExtent);
        result.topologies = ReadR32Image(
            dynamic_cast<const IGraphImage*>(builder.ResolveResource(MeshletVisibility::kVisibilityTriangle)), kExtent,
            kExtent);
        result.depth = ReadDepthImage(
            dynamic_cast<const IGraphImage*>(builder.ResolveResource(MeshletVisibility::kVisibilityDepth)), kExtent,
            kExtent);
    }
    return result;
}

RunResult RunVisibility(MeshletScene& scene, const TestCamera& camera, bool bReadImages)
{
    RenderGraphBuilder builder(GetRendererGraphServices());
    AddMeshletVisibilityPass(builder, MeshletVisibilityPassCreateInfo{.extent = {kExtent, kExtent},
                                                                      .pScene = &scene,
                                                                      .viewProj = camera.viewProjection,
                                                                      .cameraPosition = camera.eye});
    builder.Build();
    builder.Execute();
    return ReadRunResult(builder, bReadImages);
}

void RequireMeshletDevice()
{
    const auto* pDevice = GetRendererDevice();
    if (!pDevice->IsMeshShaderEnabled()) SKIP("VK_EXT_mesh_shader meshShader tier is not enabled on this device");
    if (!pDevice->IsDescriptorHeapEnabled()) SKIP("descriptor heap is not enabled on this device");
    const VkPhysicalDeviceMeshShaderPropertiesEXT& limits = pDevice->GetMeshShaderProperties();
    if (limits.maxMeshOutputVertices < MESHLET_MAX_VERTICES || limits.maxMeshOutputPrimitives < MESHLET_MAX_TRIANGLES)
    {
        SKIP("device mesh-shader limits cannot hold the compiled 64v/126t meshlet profile");
    }
}

std::vector<VisiblePair> GpuVisiblePairs(const RunResult& result)
{
    std::vector<VisiblePair> pairs;
    pairs.reserve(result.drawData.size());
    for (const MeshletDrawData& draw : result.drawData) pairs.emplace_back(draw.meshletIndex, draw.instanceIndex);
    std::sort(pairs.begin(), pairs.end());
    return pairs;
}

void CheckCullMatchesCpu(const RunResult& gpu, const MeshletScene& scene, const TestCamera& camera)
{
    const std::vector<VisiblePair> cpu = CpuCull(scene, camera);
    INFO("GPU visible = " << gpu.count << ", CPU visible = " << cpu.size());
    REQUIRE(gpu.count == gpu.drawData.size());
    REQUIRE(gpu.count == cpu.size());
    CHECK(GpuVisiblePairs(gpu) == cpu);
}

struct CpuPixel
{
    bool bAmbiguous = false;
    bool bCovered = false;
    uint32_t meshletId = MESHLET_VISIBILITY_BACKGROUND;
    uint32_t topology = MESHLET_VISIBILITY_BACKGROUND;
    float depth = 0.0F;
};

float Cross2(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }

float PointSegmentDistance(glm::vec2 p, glm::vec2 a, glm::vec2 b)
{
    const glm::vec2 ab = b - a;
    const float lengthSquared = glm::dot(ab, ab);
    const float t = lengthSquared > 0.0F ? glm::clamp(glm::dot(p - a, ab) / lengthSquared, 0.0F, 1.0F) : 0.0F;
    return glm::length(p - (a + ab * t));
}

/// CPU visibility reference: project every CPU-visible meshlet triangle with the same reversed-Z
/// view-projection, rasterise pixel centres with barycentrics and keep the nearest depth. Pixels within
/// one pixel of any triangle edge are marked ambiguous and skipped, because the hardware's top-left fill
/// convention is not part of this test's contract.
std::vector<CpuPixel> RasterizeReference(const MeshletScene& scene, const std::vector<VisiblePair>& visible,
                                         const glm::mat4& viewProjection)
{
    const auto& positions = scene.GetCpuPositions();
    const auto& meshletVertexIndices = scene.GetCpuMeshletVertexIndices();
    const auto& meshletTriangles = scene.GetCpuMeshletTriangles();
    const auto& meshlets = scene.GetCpuMeshlets();
    const auto& instances = scene.GetCpuInstances();

    std::vector<CpuPixel> pixels(static_cast<size_t>(kExtent) * kExtent);

    for (const VisiblePair& pair : visible)
    {
        const MeshletGpuRecord& meshlet = meshlets[pair.first];
        const glm::mat4& world = instances[pair.second].world;
        for (uint32_t triangle = 0; triangle < meshlet.range.w; ++triangle)
        {
            const uint32_t packed = meshletTriangles[meshlet.range.y + triangle];
            uint32_t local[3] = {packed & 0xFFU, (packed >> 8) & 0xFFU, (packed >> 16) & 0xFFU};
            glm::vec4 clip[3];
            glm::vec2 screen[3];
            bool bInFront = true;
            for (int corner = 0; corner < 3; ++corner)
            {
                const uint32_t globalVertex = meshletVertexIndices[meshlet.range.x + local[corner]];
                const glm::vec4 worldPosition = world * positions[globalVertex];
                clip[corner] = viewProjection * worldPosition;
                if (clip[corner].w <= 1e-6F)
                {
                    bInFront = false;
                    break;
                }
                const glm::vec3 ndc = glm::vec3(clip[corner]) / clip[corner].w;
                screen[corner] = glm::vec2((ndc.x * 0.5F + 0.5F) * static_cast<float>(kExtent),
                                           (ndc.y * 0.5F + 0.5F) * static_cast<float>(kExtent));
            }
            if (!bInFront) continue;

            const float area = Cross2(screen[1] - screen[0], screen[2] - screen[0]);
            if (std::abs(area) <= 1e-6F) continue;

            const int minX =
                std::max(0, static_cast<int>(std::floor(std::min({screen[0].x, screen[1].x, screen[2].x}))));
            const int maxX = std::min(static_cast<int>(kExtent) - 1,
                                      static_cast<int>(std::ceil(std::max({screen[0].x, screen[1].x, screen[2].x}))));
            const int minY =
                std::max(0, static_cast<int>(std::floor(std::min({screen[0].y, screen[1].y, screen[2].y}))));
            const int maxY = std::min(static_cast<int>(kExtent) - 1,
                                      static_cast<int>(std::ceil(std::max({screen[0].y, screen[1].y, screen[2].y}))));
            for (int y = minY; y <= maxY; ++y)
            {
                for (int x = minX; x <= maxX; ++x)
                {
                    const glm::vec2 point(static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F);
                    const size_t index = static_cast<size_t>(y) * kExtent + static_cast<size_t>(x);
                    const float edgeDistance = std::min({PointSegmentDistance(point, screen[1], screen[2]),
                                                         PointSegmentDistance(point, screen[2], screen[0]),
                                                         PointSegmentDistance(point, screen[0], screen[1])});
                    if (edgeDistance < 1.0F)
                    {
                        pixels[index].bAmbiguous = true;
                        continue;
                    }

                    const float w0 = Cross2(screen[1] - point, screen[2] - point) / area;
                    const float w1 = Cross2(screen[2] - point, screen[0] - point) / area;
                    const float w2 = Cross2(screen[0] - point, screen[1] - point) / area;
                    if (w0 < 0.0F || w1 < 0.0F || w2 < 0.0F) continue;

                    const float z0 = clip[0].z / clip[0].w;
                    const float z1 = clip[1].z / clip[1].w;
                    const float z2 = clip[2].z / clip[2].w;
                    const float depth = w0 * z0 + w1 * z1 + w2 * z2;
                    CpuPixel& pixel = pixels[index];
                    if (!pixel.bCovered || depth > pixel.depth + 1e-6F)
                    {
                        pixel.bCovered = true;
                        pixel.depth = depth;
                        pixel.meshletId = pair.first;
                        pixel.topology =
                            (triangle << MESHLET_TRIANGLE_ID_SHIFT) | (pair.second & MESHLET_INSTANCE_ID_MASK);
                    }
                    else if (std::abs(depth - pixel.depth) <= 1e-6F && pixel.meshletId != pair.first)
                    {
                        // Coplanar triangles from different draws are a tie the depth buffer resolves by
                        // draw order; do not compare such pixels.
                        pixel.bAmbiguous = true;
                    }
                }
            }
        }
    }
    return pixels;
}

void CheckPixelsMatchReference(const RunResult& gpu, const std::vector<CpuPixel>& reference)
{
    REQUIRE(gpu.meshletIds.size() == reference.size());
    REQUIRE(gpu.topologies.size() == reference.size());
    REQUIRE(gpu.depth.size() == reference.size());

    size_t checked = 0;
    size_t geometryPixels = 0;
    size_t backgroundPixels = 0;
    size_t idMismatches = 0;
    size_t topologyMismatches = 0;
    size_t depthMismatches = 0;
    for (size_t i = 0; i < reference.size(); ++i)
    {
        if (reference[i].bAmbiguous) continue;
        ++checked;
        if (reference[i].bCovered)
            ++geometryPixels;
        else
            ++backgroundPixels;
        if (gpu.meshletIds[i] != reference[i].meshletId) ++idMismatches;
        if (gpu.topologies[i] != reference[i].topology) ++topologyMismatches;
        if (std::abs(gpu.depth[i] - reference[i].depth) > 1e-4F) ++depthMismatches;
    }
    INFO("checked " << checked << " pixels (" << geometryPixels << " geometry, " << backgroundPixels
                    << " background); mismatches id=" << idMismatches << " topology=" << topologyMismatches
                    << " depth=" << depthMismatches);
    REQUIRE(checked > 1000);
    REQUIRE(geometryPixels > 100);
    CHECK(idMismatches == 0);
    CHECK(topologyMismatches == 0);
    CHECK(depthMismatches == 0);
}

/// CPU mirror of meshletResolve.frag.heap's deterministic palette.
glm::vec4 ExpectedResolveColor(uint32_t meshletId, uint32_t topology, float depth)
{
    if (meshletId == MESHLET_VISIBILITY_BACKGROUND)
    {
        return {0.035F, 0.04F, 0.055F, 1.0F};
    }
    const uint32_t instanceId = topology & MESHLET_INSTANCE_ID_MASK;
    const uint32_t triangleId = topology >> MESHLET_TRIANGLE_ID_SHIFT;
    uint32_t hash = meshletId * 2654435761u;
    hash ^= instanceId * 40503u;
    hash ^= triangleId * 2246822519u;
    hash ^= hash >> 15;
    glm::vec3 color = glm::vec3(static_cast<float>(hash & 255u), static_cast<float>((hash >> 8) & 255u),
                                static_cast<float>((hash >> 16) & 255u)) /
                      255.0F;
    color = 0.25F + 0.75F * color;
    const float shade = 0.35F + 0.65F * std::clamp(depth, 0.0F, 1.0F);
    return {color * shade, 1.0F};
}

/// Read an R16G16B16A16_SFLOAT attachment written by the resolve node and decode it to floats.
std::vector<glm::vec4> ReadRgba16fImage(const IGraphImage* pImage, uint32_t width, uint32_t height)
{
    if (pImage == nullptr) throw std::runtime_error("Resolve image did not resolve");
    struct HalfPixel
    {
        uint16_t r;
        uint16_t g;
        uint16_t b;
        uint16_t a;
    };
    static_assert(sizeof(HalfPixel) == 8, "RGBA16F pixel must be 8 bytes");
    const size_t bytes = static_cast<size_t>(width) * height * sizeof(HalfPixel);
    BufferResource readback(VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, bytes);
    GetRendererDevice()->ExecuteImmediateCommand(
        [&](VkCommandBuffer commandBuffer)
        {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.image = pImage->getImage();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(commandBuffer, &dependency);

            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(commandBuffer, pImage->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   readback.buffer(), 1, &region);
        });
    std::vector<HalfPixel> packed(static_cast<size_t>(width) * height);
    std::memcpy(packed.data(), readback.Map(), bytes);
    readback.Unmap();
    std::vector<glm::vec4> result;
    result.reserve(packed.size());
    for (const HalfPixel& pixel : packed)
    {
        const glm::vec2 rg =
            glm::unpackHalf2x16(static_cast<uint32_t>(pixel.r) | (static_cast<uint32_t>(pixel.g) << 16));
        const glm::vec2 ba =
            glm::unpackHalf2x16(static_cast<uint32_t>(pixel.b) | (static_cast<uint32_t>(pixel.a) << 16));
        result.emplace_back(rg.x, rg.y, ba.x, ba.y);
    }
    return result;
}

void CheckResolveMatchesReference(const std::vector<glm::vec4>& image, const MeshletScene& scene,
                                  const TestCamera& camera, bool bExpectCoverage)
{
    const std::vector<VisiblePair> visible = CpuCull(scene, camera);
    const std::vector<CpuPixel> reference = RasterizeReference(scene, visible, camera.viewProjection);
    REQUIRE(image.size() == reference.size());

    size_t checked = 0;
    size_t covered = 0;
    size_t mismatches = 0;
    for (size_t i = 0; i < reference.size(); ++i)
    {
        if (reference[i].bAmbiguous) continue;
        ++checked;
        glm::vec4 expected;
        if (reference[i].bCovered)
        {
            ++covered;
            expected = ExpectedResolveColor(reference[i].meshletId, reference[i].topology, reference[i].depth);
        }
        else
        {
            expected = ExpectedResolveColor(MESHLET_VISIBILITY_BACKGROUND, MESHLET_VISIBILITY_BACKGROUND, 0.0F);
        }
        const glm::vec4 delta = glm::abs(image[i] - expected);
        if (glm::any(glm::isnan(image[i])) || glm::any(glm::isnan(expected)) ||
            glm::any(glm::greaterThan(delta, glm::vec4(0.004F))))
        {
            ++mismatches;
        }
    }
    INFO("resolve checked " << checked << " pixels (" << covered << " covered); mismatches=" << mismatches);
    REQUIRE(checked > 1000);
    if (bExpectCoverage)
        REQUIRE(covered > 100);
    else
        CHECK(covered == 0);
    CHECK(mismatches == 0);
}

}  // namespace

TEST_CASE("MeshletVisibility: reversed-Z camera helpers convert a standard projection and view", "[MeshletVisibility]")
{
    const float nearPlane = 0.5F;
    const float farPlane = 20.0F;
    const glm::mat4 standard = glm::perspectiveRH_ZO(glm::radians(60.0F), 1.5F, nearPlane, farPlane);
    const glm::mat4 reversed = MeshletVisibility::MakeReversedZProjection(standard);
    const auto ndcZ = [](const glm::mat4& projection, float viewZ)
    {
        const glm::vec4 clip = projection * glm::vec4(0.0F, 0.0F, viewZ, 1.0F);
        return clip.z / clip.w;
    };
    CHECK(ndcZ(standard, -nearPlane) == Catch::Approx(0.0F).margin(1e-5F));
    CHECK(ndcZ(standard, -farPlane) == Catch::Approx(1.0F).margin(1e-5F));
    CHECK(ndcZ(reversed, -nearPlane) == Catch::Approx(1.0F).margin(1e-5F));
    CHECK(ndcZ(reversed, -farPlane) == Catch::Approx(0.0F).margin(1e-5F));

    // Only the clip-z row changes; x/y/w stay identical.
    const glm::vec4 point(0.6F, -0.4F, -3.0F, 1.0F);
    const glm::vec4 standardClip = standard * point;
    const glm::vec4 reversedClip = reversed * point;
    CHECK(reversedClip.x == Catch::Approx(standardClip.x));
    CHECK(reversedClip.y == Catch::Approx(standardClip.y));
    CHECK(reversedClip.w == Catch::Approx(standardClip.w));
    CHECK(reversedClip.z == Catch::Approx(standardClip.w - standardClip.z));

    const glm::vec3 eye(3.0F, -2.0F, 5.0F);
    const glm::mat4 view = glm::lookAt(eye, glm::vec3(0.0F), glm::vec3(0.0F, 1.0F, 0.0F));
    CHECK(glm::length(MeshletVisibility::CameraPositionFromView(view) - eye) == Catch::Approx(0.0F).margin(1e-5F));

    // helloVulkan's actual convention: explicit glm::perspectiveRH_ZO. Compose the camera the way
    // RenderPipeline's provider does and check the pass inputs end to end.
    const glm::mat4 appProjection = glm::perspectiveRH_ZO(glm::radians(60.0F), 1.5F, nearPlane, farPlane);
    CHECK(ndcZ(appProjection, -nearPlane) == Catch::Approx(0.0F).margin(1e-5F));
    CHECK(ndcZ(appProjection, -farPlane) == Catch::Approx(1.0F).margin(1e-5F));
    for (int column = 0; column < 4; ++column)
    {
        for (int row = 0; row < 4; ++row)
        {
            CHECK(appProjection[column][row] == Catch::Approx(standard[column][row]).margin(1e-5F));
        }
    }

    glm::mat4 composed = glm::mat4(1.0F);
    glm::vec3 composedEye(0.0F);
    MeshletVisibility::BuildMeshletCamera(view, appProjection, composed, composedEye);
    const glm::mat4 appReversed = MeshletVisibility::MakeReversedZProjection(appProjection);
    CHECK(ndcZ(appReversed, -nearPlane) == Catch::Approx(1.0F).margin(1e-5F));
    CHECK(ndcZ(appReversed, -farPlane) == Catch::Approx(0.0F).margin(1e-5F));
    CHECK(glm::length(composedEye - eye) == Catch::Approx(0.0F).margin(1e-5F));
    const glm::vec4 standardViewClip = standard * view * point;
    const glm::vec4 composedClip = composed * point;
    CHECK(composedClip.x == Catch::Approx(standardViewClip.x));
    CHECK(composedClip.y == Catch::Approx(standardViewClip.y));
    CHECK(composedClip.w == Catch::Approx(standardViewClip.w));
    CHECK(composedClip.z == Catch::Approx(standardViewClip.w - standardViewClip.z));
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: fixture requests the mesh-shader tier", "[MeshletVisibility]")
{
    if (!GetRendererDevice()->IsMeshShaderEnabled())
    {
        SKIP("VK_EXT_mesh_shader meshShader tier is not enabled on this device");
    }
    CHECK(GetRendererDevice()->IsMeshShaderEnabled());
    CHECK(GetRendererDevice()->GetMeshShaderProperties().maxMeshOutputVertices >= MESHLET_MAX_VERTICES);
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: GPU culling matches the CPU reference", "[MeshletVisibility]")
{
    RequireMeshletDevice();

    // Mesh 0: a front-facing triangle at the origin plus one far left and one far right. Mesh 1: a
    // double-sided copy at the origin, so the cone test rejects the single-sided copy from behind but
    // keeps the double-sided one. Mesh 2: the origin triangle moved +8 X by its instance transform, so
    // the test also covers bounds transformed by a non-identity world matrix.
    TestMesh single;
    single.materialIndex = 0;
    single.flags = 0;
    single.meshlets = {
        MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F}),
        MakeTriangle({-9.0F, -1.0F, 0.0F}, {-7.0F, -1.0F, 0.0F}, {-9.0F, 1.0F, 0.0F}),
        MakeTriangle({7.0F, -1.0F, 0.0F}, {9.0F, -1.0F, 0.0F}, {7.0F, 1.0F, 0.0F}),
    };
    TestMesh doubleSided;
    doubleSided.materialIndex = 1;
    doubleSided.flags = MESHLET_FLAG_DOUBLE_SIDED;
    doubleSided.meshlets = {
        MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F}),
    };
    TestMesh translated;
    translated.materialIndex = 0;
    translated.flags = 0;
    translated.meshlets = {
        MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F}),
    };

    const Assets::MeshPackage package = BuildPackage({single, doubleSided, translated});
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);
    scene.AddInstance(packageIndex, 0, glm::mat4(1.0F));
    scene.AddInstance(packageIndex, 1, glm::mat4(1.0F));
    scene.AddInstance(packageIndex, 2, glm::translate(glm::mat4(1.0F), glm::vec3(8.0F, 0.0F, 0.0F)));
    scene.Upload();
    REQUIRE(scene.GetCandidateCount() == 5);

    SECTION("front camera keeps both origin copies and culls the side triangles")
    {
        const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/false);
        CheckCullMatchesCpu(result, scene, camera);
        REQUIRE(result.count == 2);
        CHECK((GpuVisiblePairs(result) == std::vector<VisiblePair>{{0, 0}, {3, 1}}));
    }

    SECTION("camera behind the plane cone-culls single-sided but keeps the double-sided copy")
    {
        const TestCamera camera = MakeCamera({0.0F, 0.0F, -4.0F}, {0.0F, 0.0F, 0.0F});
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
        CheckCullMatchesCpu(result, scene, camera);
        REQUIRE(result.count == 1);
        CHECK((GpuVisiblePairs(result) == std::vector<VisiblePair>{{3, 1}}));

        // The double-sided copy is meshlet 3 (instance 1), so the visibility buffer must contain its ID
        // over the covered pixels and the background sentinel elsewhere; the single-sided copies must not
        // appear at all.
        const uint32_t background = static_cast<uint32_t>(
            std::count(result.meshletIds.begin(), result.meshletIds.end(), MESHLET_VISIBILITY_BACKGROUND));
        const uint32_t doubleSidedPixels =
            static_cast<uint32_t>(std::count(result.meshletIds.begin(), result.meshletIds.end(), 3U));
        INFO("background=" << background << " doubleSided=" << doubleSidedPixels);
        CHECK(background > 0);
        CHECK(doubleSidedPixels > 0);
        CHECK(background + doubleSidedPixels == result.meshletIds.size());
        CHECK(std::count(result.topologies.begin(), result.topologies.end(), 1U) > 0);
    }

    SECTION("camera looking away draws nothing and leaves the sentinel clear")
    {
        const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 5.0F});
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
        CheckCullMatchesCpu(result, scene, camera);
        REQUIRE(result.count == 0);
        CHECK(std::all_of(result.meshletIds.begin(), result.meshletIds.end(),
                          [](uint32_t id) { return id == MESHLET_VISIBILITY_BACKGROUND; }));
        CHECK(std::all_of(result.topologies.begin(), result.topologies.end(),
                          [](uint32_t id) { return id == MESHLET_VISIBILITY_BACKGROUND; }));
        CHECK(std::all_of(result.depth.begin(), result.depth.end(), [](float depth) { return depth == 0.0F; }));
    }

    SECTION("a side camera keeps only the left triangle")
    {
        const TestCamera camera = MakeCamera({-8.0F, 0.0F, 4.0F}, {-8.0F, 0.0F, 0.0F});
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/false);
        CheckCullMatchesCpu(result, scene, camera);
        REQUIRE(result.count == 1);
        CHECK((GpuVisiblePairs(result) == std::vector<VisiblePair>{{1, 0}}));
    }

    SECTION("a distant camera keeps every candidate and fills the command capacity")
    {
        const TestCamera camera = MakeCamera({0.0F, 0.0F, 25.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, 0.5F, 100.0F);
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/false);
        CheckCullMatchesCpu(result, scene, camera);
        REQUIRE(result.count == scene.GetCandidateCount());
    }
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: mesh shader writes IDs and reversed-Z depth",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    // A near quad (meshlet 0) and a larger far quad (meshlet 1) in one mesh, instanced with a
    // non-identity world transform so the mesh shader's instance matrix path is exercised too.
    TestMesh mesh;
    mesh.materialIndex = 0;
    mesh.flags = 0;
    mesh.meshlets = {
        MakeQuad(0.0F, 0.0F, 0.8F, 0.5F),
        MakeQuad(0.0F, 0.0F, 1.6F, -1.0F),
    };

    const Assets::MeshPackage package = BuildPackage({mesh});
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);
    const glm::mat4 world = glm::translate(glm::mat4(1.0F), glm::vec3(0.15F, -0.10F, 0.0F)) *
                            glm::scale(glm::mat4(1.0F), glm::vec3(0.8F, 0.8F, 1.0F));
    scene.AddInstance(packageIndex, 0, world);
    scene.Upload();

    const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
    const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
    CheckCullMatchesCpu(result, scene, camera);

    const std::vector<VisiblePair> visible = CpuCull(scene, camera);
    REQUIRE(visible.size() == 2);
    const std::vector<CpuPixel> reference = RasterizeReference(scene, visible, camera.viewProjection);
    CheckPixelsMatchReference(result, reference);

    // The reference itself must exercise both meshlets, both triangles and background; otherwise a green
    // ID comparison would only prove that two empty buffers agree.
    std::array<bool, 2> sawMeshlet{false, false};
    std::array<bool, 2> sawTriangle{false, false};
    bool bInvalidMeshlet = false;
    bool bSawBackground = false;
    for (const CpuPixel& pixel : reference)
    {
        if (!pixel.bCovered)
        {
            bSawBackground = true;
            continue;
        }
        if (pixel.meshletId >= sawMeshlet.size())
        {
            bInvalidMeshlet = true;
            continue;
        }
        sawMeshlet[pixel.meshletId] = true;
        sawTriangle[(pixel.topology >> MESHLET_TRIANGLE_ID_SHIFT) & 0xFFU] = true;
    }
    CHECK_FALSE(bInvalidMeshlet);
    CHECK(sawMeshlet[0]);
    CHECK(sawMeshlet[1]);
    CHECK(sawTriangle[0]);
    CHECK(sawTriangle[1]);
    CHECK(bSawBackground);
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: draw count resets across executions of one builder",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh mesh;
    mesh.meshlets = {MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F})};
    const Assets::MeshPackage package = BuildPackage({mesh});
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);
    scene.AddInstance(packageIndex, 0, glm::mat4(1.0F));
    scene.Upload();

    const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
    RenderGraphBuilder builder(GetRendererGraphServices());
    AddMeshletVisibilityPass(builder, MeshletVisibilityPassCreateInfo{.extent = {kExtent, kExtent},
                                                                      .pScene = &scene,
                                                                      .viewProj = camera.viewProjection,
                                                                      .cameraPosition = camera.eye});
    builder.Build();

    builder.Execute();
    const RunResult first = ReadRunResult(builder, /*bReadImages=*/false);
    REQUIRE(first.count == 1);
    builder.Execute();
    const RunResult second = ReadRunResult(builder, /*bReadImages=*/false);
    REQUIRE(second.count == 1);
    CHECK(second.drawData.size() == first.drawData.size());
    CHECK(second.drawData[0].meshletIndex == first.drawData[0].meshletIndex);
    CHECK(second.drawData[0].instanceIndex == first.drawData[0].instanceIndex);
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: consumes a compiler-produced package end to end",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    // The offline compiler's own meshoptimizer bounds/cones and shared-vertex stream, round-tripped through
    // the v1 loader, rather than the hand-built fixture above.
    const Assets::MeshPackage compiled = Assets::CompileGltfToMeshPackage("assets/triangle/scene.gltf");
    const Assets::MeshPackage package = Assets::ParseMeshPackage(Assets::SerializeMeshPackage(compiled));
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);
    scene.AddPackageInstances(packageIndex, glm::mat4(1.0F));
    scene.Upload();
    REQUIRE(scene.GetMeshletCount() == package.meshlets.size());
    REQUIRE(scene.GetCandidateCount() == package.meshlets.size());

    // The fixture's three primitives span roughly [-5, 5] in X/Y around z = 0; the fixed test camera at
    // z = 12 frames all of them.
    const TestCamera camera = MakeCamera({0.0F, 0.0F, 12.0F}, {0.0F, 0.0F, 0.0F});
    const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
    CheckCullMatchesCpu(result, scene, camera);
    const std::vector<VisiblePair> visible = CpuCull(scene, camera);
    REQUIRE(visible.size() == package.meshlets.size());

    const std::vector<CpuPixel> reference = RasterizeReference(scene, visible, camera.viewProjection);
    CheckPixelsMatchReference(result, reference);
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: maximum-profile meshlet runs every workgroup iteration",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh mesh;
    mesh.meshlets = {MakeGrid(2.0F, 7)};
    REQUIRE(mesh.meshlets[0].triangles.size() == 98);
    const Assets::MeshPackage package = BuildPackage({mesh});
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);
    scene.AddInstance(packageIndex, 0, glm::mat4(1.0F));
    scene.Upload();
    REQUIRE(scene.GetCpuMeshlets()[0].range.z == 64);
    REQUIRE(scene.GetCpuMeshlets()[0].range.w == 98);

    const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
    const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
    CheckCullMatchesCpu(result, scene, camera);
    const std::vector<VisiblePair> visible = CpuCull(scene, camera);
    REQUIRE(visible.size() == 1);
    const std::vector<CpuPixel> reference = RasterizeReference(scene, visible, camera.viewProjection);
    CheckPixelsMatchReference(result, reference);

    // All 98 triangles' primitive IDs must survive the 32-thread triangle loop.
    uint32_t highestTriangle = 0;
    for (const uint32_t topology : result.topologies)
    {
        if (topology != MESHLET_VISIBILITY_BACKGROUND)
        {
            highestTriangle = std::max(highestTriangle, topology >> MESHLET_TRIANGLE_ID_SHIFT);
        }
    }
    CHECK(highestTriangle >= 32U);
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: multiple packages compose into one scene",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh leftMesh;
    leftMesh.meshlets = {MakeQuad(-1.0F, 0.0F, 0.55F, 0.0F)};
    TestMesh rightMesh;
    rightMesh.meshlets = {MakeQuad(1.0F, 0.0F, 0.55F, 0.0F)};
    const Assets::MeshPackage leftPackage = BuildPackage({leftMesh});
    const Assets::MeshPackage rightPackage = BuildPackage({rightMesh});

    MeshletScene scene;
    const uint32_t leftIndex = scene.AddPackage(leftPackage);
    const uint32_t rightIndex = scene.AddPackage(rightPackage);
    scene.AddInstance(leftIndex, 0, glm::mat4(1.0F));
    scene.AddInstance(rightIndex, 0, glm::mat4(1.0F));
    scene.Upload();
    REQUIRE(scene.GetMeshletCount() == 2);
    REQUIRE(scene.GetCandidateCount() == 2);
    REQUIRE(scene.GetCpuMeshlets()[1].range.x > 0);  // second package's vertex indices are rebased

    const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
    const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
    CheckCullMatchesCpu(result, scene, camera);
    const std::vector<VisiblePair> visible = CpuCull(scene, camera);
    REQUIRE(visible.size() == 2);
    const std::vector<CpuPixel> reference = RasterizeReference(scene, visible, camera.viewProjection);
    CheckPixelsMatchReference(result, reference);
    CHECK(std::count(result.meshletIds.begin(), result.meshletIds.end(), 0U) > 0);
    CHECK(std::count(result.meshletIds.begin(), result.meshletIds.end(), 1U) > 0);
    CHECK(std::count(result.topologies.begin(), result.topologies.end(), 1U) > 0);
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: an empty candidate list submits no draw",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh mesh;
    mesh.meshlets = {MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F})};
    MeshletScene scene;
    scene.AddPackage(BuildPackage({mesh}));
    scene.Upload();  // no instances: dummy instance/candidate buffers, zero candidates
    REQUIRE(scene.GetCandidateCount() == 0);

    const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
    const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/true);
    CheckCullMatchesCpu(result, scene, camera);
    REQUIRE(result.count == 0);
    CHECK(std::all_of(result.meshletIds.begin(), result.meshletIds.end(),
                      [](uint32_t id) { return id == MESHLET_VISIBILITY_BACKGROUND; }));
    CHECK(std::all_of(result.depth.begin(), result.depth.end(), [](float depth) { return depth == 0.0F; }));
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: non-similarity and mirrored transforms stay conservative",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh mesh;
    mesh.meshlets = {MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F})};
    const Assets::MeshPackage package = BuildPackage({mesh});
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);

    glm::mat4 shear(1.0F);
    shear[1][0] = 1.0F;                                                                             // x' = x + y
    scene.AddInstance(packageIndex, 0, glm::mat4(1.0F));                                            // instance 0
    scene.AddInstance(packageIndex, 0, glm::scale(glm::mat4(1.0F), glm::vec3(2.0F, 0.5F, 1.0F)));   // 1: non-uniform
    scene.AddInstance(packageIndex, 0, glm::scale(glm::mat4(1.0F), glm::vec3(-1.0F, 1.0F, 1.0F)));  // 2: mirror X
    scene.AddInstance(packageIndex, 0, shear);                                                      // 3: shear
    scene.Upload();
    REQUIRE(scene.GetCandidateCount() == 4);

    // The normal cone is only preserved by similarity transforms. The non-uniform and shear instances
    // therefore skip the cone test and stay conservative from either side. The mirrored instance's
    // geometric normal flips with the reflection, so the front camera sees its back and the rear camera
    // sees its front; the identity instance behaves the other way around.
    SECTION("front camera")
    {
        const TestCamera camera = MakeCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/false);
        CheckCullMatchesCpu(result, scene, camera);
        CHECK((GpuVisiblePairs(result) == std::vector<VisiblePair>{{0, 0}, {0, 1}, {0, 3}}));
    }

    SECTION("rear camera")
    {
        const TestCamera camera = MakeCamera({0.0F, 0.0F, -4.0F}, {0.0F, 0.0F, 0.0F});
        const RunResult result = RunVisibility(scene, camera, /*bReadImages=*/false);
        CheckCullMatchesCpu(result, scene, camera);
        CHECK((GpuVisiblePairs(result) == std::vector<VisiblePair>{{0, 1}, {0, 2}, {0, 3}}));
    }
}

TEST_CASE_METHOD(GraphicsMeshTestEnv, "MeshletVisibility: validates packages and freezes a scene at Upload",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh leftMesh;
    leftMesh.meshlets = {MakeQuad(-1.0F, 0.0F, 0.55F, 0.0F)};
    TestMesh rightMesh;
    rightMesh.meshlets = {MakeQuad(1.0F, 0.0F, 0.55F, 0.0F)};
    const Assets::MeshPackage leftPackage = BuildPackage({leftMesh});
    const Assets::MeshPackage validTwoMeshPackage = BuildPackage({leftMesh, rightMesh});

    // Swapping the two meshlet records keeps every stream range valid but breaks the package's
    // mesh -> contiguous-meshlet-range mapping. The scene must reject it without committing anything.
    Assets::MeshPackage ungrouped = validTwoMeshPackage;
    std::swap(ungrouped.meshlets[0], ungrouped.meshlets[1]);
    MeshletScene scene;
    CHECK_THROWS_WITH(scene.AddPackage(ungrouped), ContainsSubstring("contiguous meshlet range"));
    CHECK(scene.GetMeshletCount() == 0);
    CHECK(scene.GetCandidateCount() == 0);

    // A package whose profile exceeds the compiled mesh pipeline is rejected before upload too.
    Assets::MeshPackage oversizedProfile = leftPackage;
    oversizedProfile.header.meshletMaxVertices = 128;
    CHECK_THROWS_WITH(scene.AddPackage(oversizedProfile),
                      ContainsSubstring("exceeds the compiled mesh pipeline profile"));
    CHECK(scene.GetMeshletCount() == 0);

    const uint32_t packageIndex = scene.AddPackage(leftPackage);
    scene.Upload();
    CHECK_THROWS_WITH(scene.AddPackage(leftPackage), ContainsSubstring("after Upload"));
    CHECK_THROWS_WITH(scene.AddInstance(packageIndex, 0, glm::mat4(1.0F)), ContainsSubstring("after Upload"));
    CHECK_THROWS_WITH(scene.Upload(), ContainsSubstring("more than once"));
}

TEST_CASE_METHOD(GraphicsMeshTestEnv,
                 "MeshletVisibility: camera provider drives culling and debug resolve per execution",
                 "[MeshletVisibility]")
{
    RequireMeshletDevice();

    TestMesh mesh;
    mesh.meshlets = {MakeTriangle({-1.0F, -1.0F, 0.0F}, {1.0F, -1.0F, 0.0F}, {-1.0F, 1.0F, 0.0F})};
    const Assets::MeshPackage package = BuildPackage({mesh});
    MeshletScene scene;
    const uint32_t packageIndex = scene.AddPackage(package);
    scene.AddInstance(packageIndex, 0, glm::mat4(1.0F));
    scene.Upload();
    REQUIRE(scene.GetCandidateCount() == 1);

    // A full-screen quad in clip space for triangle.vert; UV (0,0) is the top-left pixel, matching the
    // visibility targets and the CPU reference's row order.
    const std::vector<Vertex> quadVertices = {
        {{-1.0F, -1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 0.0F, 0.0F}},
        {{1.0F, -1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, {1.0F, 0.0F, 0.0F, 0.0F}},
        {{1.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F, 0.0F}},
        {{-1.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}, {0.0F, 1.0F, 1.0F, 0.0F}},
    };
    const std::vector<Index> quadIndices = {0, 1, 2, 2, 3, 0};
    auto* pQuadVertices =
        GetRenderResourceManager()->GetVertexBuffer<Vertex>("MeshletResolveTestQuadVertices", quadVertices);
    auto* pQuadIndices = GetRenderResourceManager()->GetIndexBuffer("MeshletResolveTestQuadIndices", quadIndices);
    REQUIRE(pQuadVertices != nullptr);
    REQUIRE(pQuadIndices != nullptr);

    TestCamera currentCamera = MakeAppCamera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
    const TestCamera frontCamera = currentCamera;
    const TestCamera rearCamera = MakeAppCamera({0.0F, 0.0F, -4.0F}, {0.0F, 0.0F, 0.0F});

    constexpr const char* kQuadVertices = "MeshletResolveTestQuadVertices";
    constexpr const char* kQuadIndices = "MeshletResolveTestQuadIndices";
    constexpr const char* kResolveOutput = "MeshletResolveTestColor";
    RenderGraphBuilder builder(GetRendererGraphServices());
    builder.ImportResource(kQuadVertices, pQuadVertices);
    builder.ImportResource(kQuadIndices, pQuadIndices);
    MeshletVisibilityPassCreateInfo visibilityInfo{};
    visibilityInfo.extent = {kExtent, kExtent};
    visibilityInfo.pScene = &scene;
    // The static fields are deliberately stale (identity/zero): only the provider may drive the camera.
    visibilityInfo.viewProj = glm::mat4(1.0F);
    visibilityInfo.cameraPosition = glm::vec3(0.0F);
    visibilityInfo.cameraProvider = [&currentCamera](glm::mat4& viewProj, glm::vec3& cameraPosition)
    {
        // Same composition RenderPipeline's provider performs: the camera keeps its standard [0,1]
        // projection and the pass receives reversed-Z + the derived eye every execution.
        MeshletVisibility::BuildMeshletCamera(currentCamera.view, currentCamera.projection, viewProj, cameraPosition);
    };
    AddMeshletVisibilityPass(builder, visibilityInfo);
    AddMeshletResolvePass(builder, MeshletResolvePassCreateInfo{.extent = {kExtent, kExtent},
                                                                .outputImage = kResolveOutput,
                                                                .vertexBuffer = kQuadVertices,
                                                                .indexBuffer = kQuadIndices,
                                                                .quadIndexCount = 6,
                                                                .quadIndexOffset = 0});
    builder.Build();

    const auto readState = [&]()
    {
        const RunResult run = ReadRunResult(builder, /*bReadImages=*/false);
        const auto* pResolve = dynamic_cast<const IGraphImage*>(builder.ResolveResource(kResolveOutput));
        return std::pair<RunResult, std::vector<glm::vec4>>{run, ReadRgba16fImage(pResolve, kExtent, kExtent)};
    };

    builder.Execute();
    auto [frontRun, frontImage] = readState();
    REQUIRE(frontRun.count == 1);
    CheckResolveMatchesReference(frontImage, scene, frontCamera, /*bExpectCoverage=*/true);

    // Move the camera behind the single-sided triangle without rebuilding the graph: the provider must
    // make the cull node reject the meshlet and the resolve node overwrite every pixel with background.
    currentCamera = rearCamera;
    builder.Execute();
    auto [rearRun, rearImage] = readState();
    CHECK(rearRun.count == 0);
    CheckResolveMatchesReference(rearImage, scene, rearCamera, /*bExpectCoverage=*/false);

    currentCamera = frontCamera;
    builder.Execute();
    auto [secondFrontRun, secondFrontImage] = readState();
    CHECK(secondFrontRun.count == 1);
    CheckResolveMatchesReference(secondFrontImage, scene, frontCamera, /*bExpectCoverage=*/true);
}

TEST_CASE_METHOD(GraphicsTestEnv, "MeshletVisibility: loader joins imported glTF nodes to a compiled package",
                 "[MeshletVisibility]")
{
    // The importer reads the triangle scene directly (not through the process-wide SceneManager) so the
    // test owns the only scenes and can verify the world transforms the loader consumes.
    SceneImportOptions importOptions;
    importOptions.loadTextures = false;
    const size_t texturesBefore = GetTextureResourceManager()->GetTextures().size();
    GLTFImporter importer(importOptions);
    std::vector<Scene> scenes = importer.ImportScene("assets/triangle/scene.gltf", /*sourceFileIndex=*/0);
    REQUIRE(scenes.size() == 1);
    CHECK(GetTextureResourceManager()->GetTextures().size() == texturesBefore);

    const Assets::MeshPackage compiled = Assets::CompileGltfToMeshPackage("assets/triangle/scene.gltf");
    const Assets::MeshPackage package = Assets::ParseMeshPackage(Assets::SerializeMeshPackage(compiled));
    REQUIRE(package.header.sourceHash != 0);

    // Give each geometry node a distinct local offset keyed by its source mesh index. The triangle glTF's
    // three mesh nodes otherwise share one world transform, so a loader that mixed up nodes or used the
    // wrong node's matrix could still match an order-only expected list.
    std::function<void(SceneNode*)> offsetNodes = [&](SceneNode* pNode)
    {
        if (auto* pGeometryNode = dynamic_cast<GeometrySceneNode*>(pNode))
        {
            const Geometry* pGeometry = pGeometryNode->GetGeometry();
            REQUIRE(pGeometry != nullptr);
            REQUIRE(!pGeometry->getSubmeshes().empty());
            const uint32_t sourceMesh = pGeometry->getSubmeshes().front()->GetSourceMeshIndex();
            pGeometryNode->SetMatrix(
                glm::translate(glm::mat4(1.0F), glm::vec3(3.0F * sourceMesh, -2.0F * sourceMesh, 0.5F * sourceMesh)));
        }
        for (const auto& pChild : pNode->GetChildren())
        {
            offsetNodes(pChild.get());
        }
    };
    offsetNodes(scenes[0].GetRoot());

    DrawLists drawLists;
    {
        const DrawLists& sceneLists = scenes[0].GatherDrawLists();
        for (size_t list = 0; list < DrawLists::DL_COUNT; ++list)
        {
            drawLists.m_aDrawLists[list] = sceneLists.m_aDrawLists[list];
        }
    }

    std::vector<uint32_t> sourceMeshes;
    std::vector<glm::mat4> expectedWorld;
    for (const SceneNode* pNode : drawLists.m_aDrawLists[DrawLists::DL_OPAQUE])
    {
        const auto* pGeometryNode = static_cast<const GeometrySceneNode*>(pNode);
        const Geometry* pGeometry = pGeometryNode->GetGeometry();
        REQUIRE(pGeometry != nullptr);
        for (const auto& pSubmesh : pGeometry->getSubmeshes())
        {
            CHECK(pSubmesh->GetSourceFileIndex() == 0);
            CHECK(pSubmesh->GetSourcePrimitiveIndex() == 0);
            CHECK(pSubmesh->GetSourceHash() == package.header.sourceHash);
            sourceMeshes.push_back(pSubmesh->GetSourceMeshIndex());
            if (pSubmesh->HasMaterial() && pSubmesh->GetMaterial().IsTransparent()) continue;
            expectedWorld.push_back(pGeometry->GetWorldMatrix());
        }
    }
    std::sort(sourceMeshes.begin(), sourceMeshes.end());
    REQUIRE(sourceMeshes.size() == 3);
    CHECK(sourceMeshes == std::vector<uint32_t>{0, 1, 2});
    REQUIRE(expectedWorld.size() == 3);
    CHECK(expectedWorld[0] != expectedWorld[1]);
    CHECK(expectedWorld[1] != expectedWorld[2]);
    CHECK(expectedWorld[0] != expectedWorld[2]);

    MeshletScene meshletScene;
    const std::array<const Assets::MeshPackage*, 1> packages = {&package};
    const std::array<std::string, 1> labels = {"assets/triangle/scene.gltf"};
    const MeshletSceneLoadStats stats = LoadMeshletSceneFromDrawLists(meshletScene, packages, drawLists, labels);
    CHECK(stats.packageCount == 1);
    CHECK(stats.instanceCount == 3);
    CHECK(stats.meshletCount == package.meshlets.size());
    CHECK(stats.candidateCount == package.meshlets.size());
    CHECK(stats.skippedTransparentSubmeshes == 0);

    const auto& instances = meshletScene.GetCpuInstances();
    REQUIRE(instances.size() == expectedWorld.size());
    bool bSawNonIdentity = false;
    for (size_t i = 0; i < instances.size(); ++i)
    {
        CHECK(instances[i].world == expectedWorld[i]);
        for (int column = 0; column < 4; ++column)
        {
            for (int row = 0; row < 4; ++row)
            {
                if (instances[i].world[column][row] != glm::mat4(1.0F)[column][row]) bSawNonIdentity = true;
            }
        }
    }
    CHECK(bSawNonIdentity);
    CHECK(instances[0].world != instances[1].world);
    CHECK(instances[1].world != instances[2].world);
    CHECK(instances[0].world != instances[2].world);

    // The package's source ids are the join key: changing one makes the matching primitive unmatchable,
    // which must throw with the source mesh/primitive in the message instead of drawing the wrong mesh.
    Assets::MeshPackage mismatched = package;
    mismatched.meshes[0].sourceMeshIndex = 99;
    MeshletScene mismatchScene;
    const std::array<const Assets::MeshPackage*, 1> mismatchedPackages = {&mismatched};
    CHECK_THROWS_WITH(
        LoadMeshletSceneFromDrawLists(mismatchScene, mismatchedPackages, drawLists, labels),
        ContainsSubstring("assets/triangle/scene.gltf") && ContainsSubstring("has no mesh for source mesh"));
    CHECK(mismatchScene.GetMeshletCount() == 0);
    CHECK(mismatchScene.GetCandidateCount() == 0);

    // A package compiled from another file fails the source-hash check even if its source ids happen to
    // cover the same indices (all glTF files start at mesh 0), so order-only CLI pairing cannot silently
    // draw the wrong file's geometry.
    Assets::MeshPackage wrongSource = package;
    wrongSource.header.sourceHash ^= 1;
    MeshletScene wrongSourceScene;
    const std::array<const Assets::MeshPackage*, 1> wrongSourcePackages = {&wrongSource};
    CHECK_THROWS_WITH(LoadMeshletSceneFromDrawLists(wrongSourceScene, wrongSourcePackages, drawLists, labels),
                      ContainsSubstring("has source hash") && ContainsSubstring("imported glTF has"));
    CHECK(wrongSourceScene.GetMeshletCount() == 0);

    Assets::MeshPackage duplicateSource = package;
    duplicateSource.meshes[1].sourceMeshIndex = duplicateSource.meshes[0].sourceMeshIndex;
    duplicateSource.meshes[1].sourcePrimitiveIndex = duplicateSource.meshes[0].sourcePrimitiveIndex;
    MeshletScene duplicateScene;
    const std::array<const Assets::MeshPackage*, 1> duplicatePackages = {&duplicateSource};
    CHECK_THROWS_WITH(LoadMeshletSceneFromDrawLists(duplicateScene, duplicatePackages, drawLists, labels),
                      ContainsSubstring("duplicate source mesh/primitive"));
    CHECK(duplicateScene.GetMeshletCount() == 0);

    const std::array<const Assets::MeshPackage*, 1> nullPackages = {nullptr};
    MeshletScene nullScene;
    CHECK_THROWS_WITH(LoadMeshletSceneFromDrawLists(nullScene, nullPackages, drawLists, labels),
                      ContainsSubstring("no package was loaded for 'assets/triangle/scene.gltf'"));
    CHECK(nullScene.GetMeshletCount() == 0);

    // A submesh whose source file index is beyond the package list is rejected before any package is
    // committed (the caller must provide exactly one package per scene file).
    const SceneNode* pFirstNode = drawLists.m_aDrawLists[DrawLists::DL_OPAQUE].front();
    Submesh* pFirstSubmesh =
        static_cast<const GeometrySceneNode*>(pFirstNode)->GetGeometry()->getSubmeshes().front().get();
    const uint32_t savedMesh = pFirstSubmesh->GetSourceMeshIndex();
    const uint64_t savedHash = pFirstSubmesh->GetSourceHash();
    pFirstSubmesh->SetSource(1, savedMesh, 0, savedHash);
    MeshletScene fileRangeScene;
    CHECK_THROWS_WITH(LoadMeshletSceneFromDrawLists(fileRangeScene, packages, drawLists, labels),
                      ContainsSubstring("references") && ContainsSubstring("only 1 package"));
    CHECK(fileRangeScene.GetMeshletCount() == 0);
    pFirstSubmesh->SetSource(0, savedMesh, 0, savedHash);

    // Transparent-only nodes are absent from DL_OPAQUE but still reported as omitted from the meshlet
    // path (the core Sponza count depends on this).
    Material& transparentMaterial = GetMaterialManager()->GetOrCreateMaterial("MeshletLoaderTransparentTest");
    transparentMaterial.SetTransparent();
    Geometry transparentGeometry(std::make_unique<Submesh>(0));
    transparentGeometry.getSubmeshes().front()->SetMaterialIndex(transparentMaterial.GetMaterialIndex());
    GeometrySceneNode transparentNode;
    transparentNode.SetGeometry(&transparentGeometry);
    DrawLists transparentOnly;
    transparentOnly.m_aDrawLists[DrawLists::DL_TRANSPARENT].push_back(&transparentNode);
    MeshletScene transparentScene;
    const MeshletSceneLoadStats transparentStats =
        LoadMeshletSceneFromDrawLists(transparentScene, packages, transparentOnly, labels);
    CHECK(transparentStats.instanceCount == 0);
    CHECK(transparentStats.candidateCount == 0);
    CHECK(transparentStats.skippedTransparentSubmeshes == 1);
    transparentMaterial.SetOpaque();

    meshletScene.Upload();
    CHECK(meshletScene.IsUploaded());
}

TEST_CASE_METHOD(GraphicsTestEnv, "MeshletVisibility: loader maps multiple primitives on one node",
                 "[MeshletVisibility]")
{
    SceneImportOptions importOptions;
    importOptions.loadTextures = false;
    GLTFImporter importer(importOptions);
    std::vector<Scene> scenes = importer.ImportScene("assets/triangle/scene.gltf", /*sourceFileIndex=*/0);
    REQUIRE(scenes.size() == 1);

    GeometrySceneNode* pGeometryNode = nullptr;
    std::function<void(SceneNode*)> findGeometry = [&](SceneNode* pNode)
    {
        if (pGeometryNode == nullptr)
        {
            if (auto* pCandidate = dynamic_cast<GeometrySceneNode*>(pNode)) pGeometryNode = pCandidate;
        }
        for (const auto& pChild : pNode->GetChildren()) findGeometry(pChild.get());
    };
    findGeometry(scenes[0].GetRoot());
    REQUIRE(pGeometryNode != nullptr);
    Geometry* pGeometry = pGeometryNode->GetGeometry();
    REQUIRE(pGeometry != nullptr);
    REQUIRE(pGeometry->getSubmeshes().size() == 1);

    const Submesh& firstSubmesh = *pGeometry->getSubmeshes().front();
    const uint32_t sourceMesh = firstSubmesh.GetSourceMeshIndex();
    const uint32_t materialIndex = firstSubmesh.GetMaterialIndex();
    const uint64_t sourceHash = firstSubmesh.GetSourceHash();
    REQUIRE(sourceHash != 0);

    // Give the node a second primitive: same glTF mesh, primitive index 1. The synthetic package carries
    // two meshes for (source mesh, primitive 0) and (source mesh, primitive 1).
    auto pSecondSubmesh = std::make_unique<Submesh>(firstSubmesh.GetMeshIndex());
    pSecondSubmesh->SetMaterialIndex(materialIndex);
    pSecondSubmesh->SetSource(0, sourceMesh, 1, sourceHash);
    pGeometry->appendSubmesh(std::move(pSecondSubmesh));

    TestMesh primitive0;
    primitive0.meshlets = {MakeQuad(-1.0F, 0.0F, 0.55F, 0.0F)};
    TestMesh primitive1;
    primitive1.meshlets = {MakeQuad(1.0F, 0.0F, 0.55F, 0.0F)};
    Assets::MeshPackage package = BuildPackage({primitive0, primitive1});
    package.header.sourceHash = sourceHash;
    package.meshes[0].sourceMeshIndex = sourceMesh;
    package.meshes[0].sourcePrimitiveIndex = 0;
    package.meshes[1].sourceMeshIndex = sourceMesh;
    package.meshes[1].sourcePrimitiveIndex = 1;

    DrawLists drawLists;
    const DrawLists& sceneLists = scenes[0].GatherDrawLists();
    drawLists.m_aDrawLists[DrawLists::DL_OPAQUE] = {pGeometryNode};
    drawLists.m_aDrawLists[DrawLists::DL_TRANSPARENT] = sceneLists.m_aDrawLists[DrawLists::DL_TRANSPARENT];

    MeshletScene scene;
    const std::array<const Assets::MeshPackage*, 1> packages = {&package};
    const std::array<std::string, 1> labels = {"assets/triangle/scene.gltf"};
    const MeshletSceneLoadStats stats = LoadMeshletSceneFromDrawLists(scene, packages, drawLists, labels);
    CHECK(stats.packageCount == 1);
    CHECK(stats.instanceCount == 2);
    CHECK(stats.meshletCount == 2);
    CHECK(stats.candidateCount == 2);
    CHECK(stats.skippedTransparentSubmeshes == 0);

    const auto& instances = scene.GetCpuInstances();
    REQUIRE(instances.size() == 2);
    CHECK(instances[0].world == pGeometry->GetWorldMatrix());
    CHECK(instances[1].world == pGeometry->GetWorldMatrix());
    const auto& candidates = scene.GetCpuCandidates();
    REQUIRE(candidates.size() == 2);
    CHECK(candidates[0].meshletIndex == 0);
    CHECK(candidates[1].meshletIndex == 1);
}
