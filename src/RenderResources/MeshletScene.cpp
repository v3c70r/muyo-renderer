#include "MeshletScene.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>

#include "VkMemoryAllocator.h"
#include "VkRenderDevice.h"

namespace Muyo
{
namespace
{
static_assert(static_cast<uint32_t>(Assets::MeshFlag::DoubleSided) == MESHLET_FLAG_DOUBLE_SIDED,
              "MeshletScene and the shaders must agree on the DoubleSided bit");
static_assert(static_cast<uint32_t>(Assets::MeshFlag::AlphaMask) == MESHLET_FLAG_ALPHA_MASK,
              "MeshletScene and the shaders must agree on the AlphaMask bit");
static_assert(static_cast<uint32_t>(Assets::MeshFlag::AlphaBlend) == MESHLET_FLAG_ALPHA_BLEND,
              "MeshletScene and the shaders must agree on the AlphaBlend bit");

[[noreturn]] void Fail(const std::string& message) { throw std::runtime_error("MeshletScene: " + message); }
}  // namespace

MeshletScene::~MeshletScene() = default;

uint32_t MeshletScene::AddPackage(const Assets::MeshPackage& package)
{
    if (m_bUploaded) Fail("cannot add a package after Upload");
    if (package.meshes.empty() || package.meshlets.empty() || package.vertices.empty())
    {
        Fail("cannot add an empty package");
    }
    if (package.header.meshletMaxVertices > MESHLET_MAX_VERTICES ||
        package.header.meshletMaxTriangles > MESHLET_MAX_TRIANGLES)
    {
        Fail("package profile " + std::to_string(package.header.meshletMaxVertices) + "v/" +
             std::to_string(package.header.meshletMaxTriangles) + "t exceeds the compiled mesh pipeline profile " +
             std::to_string(MESHLET_MAX_VERTICES) + "v/" + std::to_string(MESHLET_MAX_TRIANGLES) + "t");
    }
    if ((package.meshletTriangles.size() % 3) != 0)
    {
        Fail("meshlet triangle bytes are not a multiple of three");
    }
    constexpr std::size_t kMaxU32 = std::numeric_limits<uint32_t>::max();
    if (m_positions.size() + package.vertices.size() > kMaxU32 ||
        m_meshletVertexIndices.size() + package.meshletVertexIndices.size() > kMaxU32 ||
        m_meshletTriangles.size() + package.meshletTriangles.size() / 3 > kMaxU32 ||
        m_meshlets.size() + package.meshlets.size() > kMaxU32 || m_meshes.size() + package.meshes.size() > kMaxU32)
    {
        Fail("adding this package exceeds the 32-bit GPU element indexing limit");
    }

    const uint32_t vertexBase = static_cast<uint32_t>(m_positions.size());
    const uint32_t meshletVertexBase = static_cast<uint32_t>(m_meshletVertexIndices.size());
    const uint32_t triangleBase = static_cast<uint32_t>(m_meshletTriangles.size());
    const uint32_t meshletBase = static_cast<uint32_t>(m_meshlets.size());
    const uint32_t meshBase = static_cast<uint32_t>(m_meshes.size());

    // Build into local vectors first: a rejected package must leave the scene unchanged.
    std::vector<glm::vec4> positions;
    positions.reserve(package.vertices.size());
    for (const Assets::MeshPackageVertex& vertex : package.vertices)
    {
        positions.emplace_back(vertex.position[0], vertex.position[1], vertex.position[2], 1.0F);
    }

    std::vector<uint32_t> meshletVertexIndices;
    meshletVertexIndices.reserve(package.meshletVertexIndices.size());
    std::vector<uint32_t> meshletTriangles;
    meshletTriangles.reserve(package.meshletTriangles.size() / 3);
    std::vector<MeshletGpuRecord> meshlets;
    meshlets.reserve(package.meshlets.size());
    std::vector<uint32_t> firstMeshletInMesh(package.meshes.size(), std::numeric_limits<uint32_t>::max());
    std::vector<uint32_t> meshletsInMesh(package.meshes.size(), 0);

    for (std::size_t localMeshlet = 0; localMeshlet < package.meshlets.size(); ++localMeshlet)
    {
        const Assets::MeshletRecord& source = package.meshlets[localMeshlet];
        if (source.meshIndex >= package.meshes.size())
        {
            Fail("meshlet " + std::to_string(localMeshlet) + " has mesh index " + std::to_string(source.meshIndex) +
                 " outside the package mesh table");
        }
        if (source.vertexCount == 0 || source.triangleCount == 0 || source.vertexCount > MESHLET_MAX_VERTICES ||
            source.triangleCount > MESHLET_MAX_TRIANGLES)
        {
            Fail("meshlet " + std::to_string(localMeshlet) + " has unsupported counts " +
                 std::to_string(source.vertexCount) + "v/" + std::to_string(source.triangleCount) + "t");
        }
        if (static_cast<std::uint64_t>(source.vertexOffset) + source.vertexCount >
                package.meshletVertexIndices.size() ||
            static_cast<std::uint64_t>(source.triangleOffset) + static_cast<std::uint64_t>(source.triangleCount) * 3 >
                package.meshletTriangles.size() ||
            (source.triangleOffset % 3) != 0)
        {
            Fail("meshlet " + std::to_string(localMeshlet) + " has an out-of-range or unaligned stream range");
        }

        // Track which mesh owns this meshlet so the mesh-to-candidate mapping can be checked against the
        // package's declared meshlet ranges before anything is committed.
        const uint32_t globalMeshlet = meshletBase + static_cast<uint32_t>(localMeshlet);
        if (firstMeshletInMesh[source.meshIndex] == std::numeric_limits<uint32_t>::max())
        {
            firstMeshletInMesh[source.meshIndex] = globalMeshlet;
        }
        ++meshletsInMesh[source.meshIndex];

        // Append this meshlet's own vertex-index and triangle slices rather than relying on package
        // meshlets being stored in stream order.
        const uint32_t meshletVertexRange = meshletVertexBase + static_cast<uint32_t>(meshletVertexIndices.size());
        for (uint32_t vertex = 0; vertex < source.vertexCount; ++vertex)
        {
            const uint32_t index = package.meshletVertexIndices[source.vertexOffset + vertex];
            if (index >= package.vertices.size())
            {
                Fail("meshlet " + std::to_string(localMeshlet) + " vertex index " + std::to_string(index) +
                     " is outside the package vertex buffer");
            }
            meshletVertexIndices.push_back(vertexBase + index);
        }

        const uint32_t packedTriangleOffset = triangleBase + static_cast<uint32_t>(meshletTriangles.size());
        for (uint32_t triangle = 0; triangle < source.triangleCount; ++triangle)
        {
            const std::size_t byteOffset = source.triangleOffset + static_cast<std::size_t>(triangle) * 3;
            const uint32_t a = package.meshletTriangles[byteOffset];
            const uint32_t b = package.meshletTriangles[byteOffset + 1];
            const uint32_t c = package.meshletTriangles[byteOffset + 2];
            if (a >= source.vertexCount || b >= source.vertexCount || c >= source.vertexCount)
            {
                Fail("meshlet " + std::to_string(localMeshlet) + " triangle " + std::to_string(triangle) +
                     " references a vertex outside the meshlet");
            }
            meshletTriangles.push_back(a | (b << 8) | (c << 16));
        }

        MeshletGpuRecord record{};
        record.range = GPU_UINT4(meshletVertexRange, packedTriangleOffset, source.vertexCount, source.triangleCount);
        record.info = GPU_UINT4(meshBase + source.meshIndex, source.materialIndex, source.flags, 0);
        record.sphere =
            GPU_FLOAT4(source.bounds.center[0], source.bounds.center[1], source.bounds.center[2], source.bounds.radius);
        record.coneApex = GPU_FLOAT4(source.bounds.coneApex[0], source.bounds.coneApex[1], source.bounds.coneApex[2],
                                     source.bounds.coneCutoff);
        record.coneAxis =
            GPU_FLOAT4(source.bounds.coneAxis[0], source.bounds.coneAxis[1], source.bounds.coneAxis[2], 0.0F);
        meshlets.push_back(record);
    }

    // The GPU candidate list assumes each mesh owns one contiguous meshlet range (the package's mesh
    // records and its meshlet table must agree). Reject a package whose table is not grouped instead of
    // silently drawing another mesh's meshlets for an instance.
    std::vector<MeshRange> meshes;
    meshes.reserve(package.meshes.size());
    for (std::size_t localMesh = 0; localMesh < package.meshes.size(); ++localMesh)
    {
        const Assets::MeshRecord& mesh = package.meshes[localMesh];
        if (static_cast<std::uint64_t>(mesh.meshletOffset) + mesh.meshletCount > package.meshlets.size())
        {
            Fail("mesh " + std::to_string(localMesh) + " meshlet range is outside the package meshlet table");
        }
        if (mesh.meshletCount == 0 || firstMeshletInMesh[localMesh] == std::numeric_limits<uint32_t>::max() ||
            firstMeshletInMesh[localMesh] != meshletBase + mesh.meshletOffset ||
            meshletsInMesh[localMesh] != mesh.meshletCount)
        {
            Fail("mesh " + std::to_string(localMesh) +
                 " does not own one contiguous meshlet range covering its declared range");
        }
        meshes.push_back(MeshRange{meshBase + static_cast<uint32_t>(localMesh), meshletBase + mesh.meshletOffset,
                                   mesh.meshletCount, mesh.materialIndex});
    }

    m_positions.insert(m_positions.end(), positions.begin(), positions.end());
    m_meshletVertexIndices.insert(m_meshletVertexIndices.end(), meshletVertexIndices.begin(),
                                  meshletVertexIndices.end());
    m_meshletTriangles.insert(m_meshletTriangles.end(), meshletTriangles.begin(), meshletTriangles.end());
    m_meshlets.insert(m_meshlets.end(), meshlets.begin(), meshlets.end());
    m_meshes.insert(m_meshes.end(), meshes.begin(), meshes.end());
    m_packages.push_back(PackageRange{meshBase, static_cast<uint32_t>(package.meshes.size())});
    return static_cast<uint32_t>(m_packages.size() - 1);
}

void MeshletScene::AddInstance(uint32_t packageIndex, uint32_t meshIndex, const glm::mat4& world)
{
    if (m_bUploaded) Fail("cannot add an instance after Upload");
    if (m_instances.size() >= (1u << MESHLET_INSTANCE_ID_BITS))
    {
        Fail("instance count exceeds the " + std::to_string(MESHLET_INSTANCE_ID_BITS) +
             "-bit visibility-buffer instance packing");
    }
    if (packageIndex >= m_packages.size())
    {
        Fail("package index " + std::to_string(packageIndex) + " is out of range");
    }
    const PackageRange& package = m_packages[packageIndex];
    if (meshIndex >= package.meshCount)
    {
        Fail("mesh index " + std::to_string(meshIndex) + " is out of range for package " +
             std::to_string(packageIndex));
    }

    const uint32_t instanceIndex = static_cast<uint32_t>(m_instances.size());
    m_instances.push_back(MeshletInstance{world});

    const MeshRange& mesh = m_meshes[package.meshBase + meshIndex];
    m_candidates.reserve(m_candidates.size() + mesh.meshletCount);
    for (uint32_t localMeshlet = 0; localMeshlet < mesh.meshletCount; ++localMeshlet)
    {
        m_candidates.push_back(
            MeshletDrawData{mesh.meshletBase + localMeshlet, instanceIndex, mesh.globalMeshIndex, mesh.materialIndex});
    }
}

void MeshletScene::AddPackageInstances(uint32_t packageIndex, const glm::mat4& world)
{
    if (m_bUploaded) Fail("cannot add instances after Upload");
    if (packageIndex >= m_packages.size())
    {
        Fail("package index " + std::to_string(packageIndex) + " is out of range");
    }
    const PackageRange package = m_packages[packageIndex];
    for (uint32_t meshIndex = 0; meshIndex < package.meshCount; ++meshIndex)
    {
        AddInstance(packageIndex, meshIndex, world);
    }
}

void MeshletScene::Upload()
{
    if (m_bUploaded) Fail("Upload called more than once; the scene's buffers are already uploaded");
    if (m_positions.empty() || m_meshlets.empty() || m_meshletVertexIndices.empty() || m_meshletTriangles.empty())
    {
        Fail("Upload called before any geometry was added");
    }

    m_pPositions =
        std::make_unique<StorageBuffer<glm::vec4>>(m_positions.data(), static_cast<uint32_t>(m_positions.size()));
    m_pPositions->SetDebugName("Meshlet positions");
    m_pMeshletVertexIndices = std::make_unique<StorageBuffer<uint32_t>>(
        m_meshletVertexIndices.data(), static_cast<uint32_t>(m_meshletVertexIndices.size()));
    m_pMeshletVertexIndices->SetDebugName("Meshlet vertex indices");
    m_pMeshletTriangles = std::make_unique<StorageBuffer<uint32_t>>(m_meshletTriangles.data(),
                                                                    static_cast<uint32_t>(m_meshletTriangles.size()));
    m_pMeshletTriangles->SetDebugName("Meshlet triangles");
    m_pMeshletRecords =
        std::make_unique<StorageBuffer<MeshletGpuRecord>>(m_meshlets.data(), static_cast<uint32_t>(m_meshlets.size()));
    m_pMeshletRecords->SetDebugName("Meshlet records");

    // Empty lists still need a valid imported buffer; the pass skips the draw when the candidate count is 0.
    static const MeshletInstance kDummyInstance{glm::mat4(1.0F)};
    static const MeshletDrawData kDummyDraw{};
    const MeshletInstance* pInstanceData = m_instances.empty() ? &kDummyInstance : m_instances.data();
    const uint32_t instanceCount = m_instances.empty() ? 1u : static_cast<uint32_t>(m_instances.size());
    m_pInstances = std::make_unique<StorageBuffer<MeshletInstance>>(pInstanceData, instanceCount);
    m_pInstances->SetDebugName("Meshlet instances");
    const MeshletDrawData* pCandidateData = m_candidates.empty() ? &kDummyDraw : m_candidates.data();
    const uint32_t candidateCount = m_candidates.empty() ? 1u : static_cast<uint32_t>(m_candidates.size());
    m_pCandidates = std::make_unique<StorageBuffer<MeshletDrawData>>(pCandidateData, candidateCount);
    m_pCandidates->SetDebugName("Meshlet candidates");
    m_bUploaded = true;
}
}  // namespace Muyo
