#include "MeshletScene.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#include "MeshletVisibilityPass.h"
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

MeshletScene::MeshletScene(const MeshletSceneCreateInfo& createInfo) : m_createInfo(createInfo) {}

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

    // Build into local vectors first: a rejected package must leave the scene unchanged. The normals
    // and UV streams ride along with the positions (#48 cut-out alpha test, #49 smooth shading).
    std::vector<glm::vec4> positions;
    positions.reserve(package.vertices.size());
    std::vector<glm::vec4> normals;
    std::vector<glm::vec2> uvs;
    normals.reserve(package.vertices.size());
    uvs.reserve(package.vertices.size());
    for (const Assets::MeshPackageVertex& vertex : package.vertices)
    {
        positions.emplace_back(vertex.position[0], vertex.position[1], vertex.position[2], 1.0F);
        normals.emplace_back(vertex.normal[0], vertex.normal[1], vertex.normal[2], 1.0F);
        uvs.emplace_back(vertex.uv0[0], vertex.uv0[1]);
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
    m_normals.insert(m_normals.end(), normals.begin(), normals.end());
    m_uvs.insert(m_uvs.end(), uvs.begin(), uvs.end());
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

void MeshletScene::SetDynamicPositionRange(uint32_t vertexOffset, uint32_t vertexCount)
{
    if (m_bUploaded) Fail("cannot declare a dynamic position range after Upload");
    if (vertexCount == 0) Fail("a dynamic position range needs at least one vertex");
    if (m_dynamicVertexCount == 0)
    {
        m_dynamicVertexBase = vertexOffset;
        m_dynamicVertexCount = vertexCount;
        return;
    }
    // The hull of every call: one staging buffer covers the whole declared range.
    const uint32_t end = std::max(m_dynamicVertexBase + m_dynamicVertexCount, vertexOffset + vertexCount);
    m_dynamicVertexBase = std::min(m_dynamicVertexBase, vertexOffset);
    m_dynamicVertexCount = end - m_dynamicVertexBase;
}

void MeshletScene::SetMeshletDynamic(uint32_t meshletIndex, const std::optional<glm::vec4>& sphere)
{
    if (m_bUploaded) Fail("cannot mark a meshlet dynamic after Upload");
    if (meshletIndex >= m_meshlets.size())
    {
        Fail("meshlet index " + std::to_string(meshletIndex) + " is out of range");
    }
    m_meshlets[meshletIndex].info.w |= MESHLET_RECORD_FLAG_DYNAMIC;
    if (sphere.has_value()) m_meshlets[meshletIndex].sphere = *sphere;
    m_bAnyDynamicMeshlet = true;
}

void MeshletScene::CreateStaging(DynamicStream& stream, uint32_t baseElement, uint32_t elementCount, size_t elementSize,
                                 const char* stagingName, const char* debugName)
{
    stream.stagingName = stagingName;
    stream.debugName = debugName;
    stream.elementSize = elementSize;
    stream.baseElement = baseElement;
    stream.elementCount = elementCount;
    stream.pStaging = std::make_unique<BufferResource>(VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU,
                                                       static_cast<size_t>(elementCount) * elementSize);
    stream.pStaging->SetDebugName(debugName);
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
    if (m_createInfo.bWithNormals)
    {
        m_pNormals =
            std::make_unique<StorageBuffer<glm::vec4>>(m_normals.data(), static_cast<uint32_t>(m_normals.size()),
                                                       /*bAllowReadback=*/false, /*bTransferSource=*/true);
        m_pNormals->SetDebugName("Meshlet normals");
    }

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

    // Cut-out accounting for the pass (#48): AlphaMask candidates go to the cut-out stream, one
    // command per MESHLET_CUTOUT_MAX_TRIANGLES slice of each.
    m_bHasAlphaMask = false;
    m_cutoutCommandCapacity = 0;
    for (const MeshletDrawData& candidate : m_candidates)
    {
        const MeshletGpuRecord& meshlet = m_meshlets[candidate.meshletIndex];
        if ((meshlet.info.z & MESHLET_FLAG_ALPHA_MASK) == 0) continue;
        m_bHasAlphaMask = true;
        m_cutoutCommandCapacity += (meshlet.range.w + MESHLET_CUTOUT_MAX_TRIANGLES - 1) / MESHLET_CUTOUT_MAX_TRIANGLES;
    }
    if (m_bHasAlphaMask)
    {
        m_pUvs = std::make_unique<StorageBuffer<glm::vec2>>(m_uvs.data(), static_cast<uint32_t>(m_uvs.size()));
        m_pUvs->SetDebugName("Meshlet uvs");
    }

    // Dynamic streams (#49): a host-visible staging mirror per updatable stream. Positions and
    // normals share the declared vertex range; the meshlet records mirror the whole record buffer.
    m_positionsStream.pDevice = m_pPositions.get();
    m_normalsStream.pDevice = m_pNormals.get();
    m_recordsStream.pDevice = m_pMeshletRecords.get();
    m_positionsStream.deviceName = MeshletVisibility::kPositions;
    m_normalsStream.deviceName = MeshletVisibility::kNormals;
    m_recordsStream.deviceName = MeshletVisibility::kMeshletRecords;
    if (m_dynamicVertexCount > 0)
    {
        if (m_dynamicVertexBase + m_dynamicVertexCount > m_positions.size())
        {
            Fail("the dynamic position range extends past the vertex count");
        }
        CreateStaging(m_positionsStream, m_dynamicVertexBase, m_dynamicVertexCount, sizeof(glm::vec4),
                      "MeshletPositionsStaging", "Meshlet positions staging");
        if (m_pNormals)
        {
            CreateStaging(m_normalsStream, m_dynamicVertexBase, m_dynamicVertexCount, sizeof(glm::vec4),
                          "MeshletNormalsStaging", "Meshlet normals staging");
        }
    }
    if (m_bAnyDynamicMeshlet)
    {
        CreateStaging(m_recordsStream, 0, static_cast<uint32_t>(m_meshlets.size()), sizeof(MeshletGpuRecord),
                      "MeshletRecordsStaging", "Meshlet records staging");
    }
    m_bUploaded = true;
}

void MeshletScene::QueueRange(DynamicStream& stream, size_t deviceOffset, size_t size, const void* pData)
{
    // Land in the staging mirror now; the pass's COPY node moves the queued range this frame.
    const size_t stagingOffset = deviceOffset - static_cast<size_t>(stream.baseElement) * stream.elementSize;
    void* pMapped = stream.pStaging->Map();
    std::memcpy(static_cast<uint8_t*>(pMapped) + stagingOffset, pData, size);
    stream.pStaging->Unmap();

    // Coalesce with overlapping or adjacent queued ranges so one vkCmdCopyBuffer region covers them.
    std::vector<VkBufferCopy>& pending = stream.pending;
    size_t begin = deviceOffset;
    size_t end = deviceOffset + size;
    size_t first = 0;
    while (first < pending.size() && pending[first].dstOffset + pending[first].size < begin) ++first;
    size_t last = first;
    while (last < pending.size() && pending[last].dstOffset <= end)
    {
        end = std::max(end, pending[last].dstOffset + pending[last].size);
        ++last;
    }
    pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(first),
                  pending.begin() + static_cast<std::ptrdiff_t>(last));
    VkBufferCopy region{};
    region.srcOffset = begin - static_cast<size_t>(stream.baseElement) * stream.elementSize;
    region.dstOffset = begin;
    region.size = end - begin;
    pending.insert(pending.begin() + static_cast<std::ptrdiff_t>(first), region);
}

void MeshletScene::UpdatePositions(uint32_t vertexOffset, uint32_t count, const glm::vec4* positions)
{
    if (!m_bUploaded || m_positionsStream.pStaging == nullptr)
    {
        Fail("UpdatePositions needs Upload and a declared dynamic position range");
    }
    if (count == 0 || positions == nullptr) Fail("UpdatePositions needs a non-empty range");
    if (vertexOffset < m_dynamicVertexBase ||
        static_cast<uint64_t>(vertexOffset) + count > static_cast<uint64_t>(m_dynamicVertexBase) + m_dynamicVertexCount)
    {
        Fail("UpdatePositions range [" + std::to_string(vertexOffset) + ", " + std::to_string(vertexOffset + count) +
             ") is outside the declared dynamic range");
    }
    std::memcpy(m_positions.data() + vertexOffset, positions, static_cast<size_t>(count) * sizeof(glm::vec4));
    QueueRange(m_positionsStream, static_cast<size_t>(vertexOffset) * sizeof(glm::vec4),
               static_cast<size_t>(count) * sizeof(glm::vec4), positions);
}

void MeshletScene::UpdateNormals(uint32_t vertexOffset, uint32_t count, const glm::vec4* normals)
{
    if (!m_bUploaded || m_normalsStream.pStaging == nullptr)
    {
        Fail("UpdateNormals needs Upload, the normals stream and a declared dynamic position range");
    }
    if (count == 0 || normals == nullptr) Fail("UpdateNormals needs a non-empty range");
    if (vertexOffset < m_dynamicVertexBase ||
        static_cast<uint64_t>(vertexOffset) + count > static_cast<uint64_t>(m_dynamicVertexBase) + m_dynamicVertexCount)
    {
        Fail("UpdateNormals range is outside the declared dynamic range");
    }
    std::memcpy(m_normals.data() + vertexOffset, normals, static_cast<size_t>(count) * sizeof(glm::vec4));
    QueueRange(m_normalsStream, static_cast<size_t>(vertexOffset) * sizeof(glm::vec4),
               static_cast<size_t>(count) * sizeof(glm::vec4), normals);
}

void MeshletScene::UpdateMeshletBounds(uint32_t meshletIndex, const glm::vec4& sphere)
{
    if (!m_bUploaded || m_recordsStream.pStaging == nullptr)
    {
        Fail("UpdateMeshletBounds needs Upload and a dynamic meshlet (SetMeshletDynamic before Upload)");
    }
    if (meshletIndex >= m_meshlets.size()) Fail("meshlet index is out of range");
    MeshletGpuRecord& meshlet = m_meshlets[meshletIndex];
    if ((meshlet.info.w & MESHLET_RECORD_FLAG_DYNAMIC) == 0)
    {
        Fail("meshlet " + std::to_string(meshletIndex) + " was not marked dynamic");
    }
    meshlet.sphere = sphere;
    QueueRange(m_recordsStream, static_cast<size_t>(meshletIndex) * sizeof(MeshletGpuRecord), sizeof(MeshletGpuRecord),
               &meshlet);
}

bool MeshletScene::HasDynamicStreams() const
{
    return m_positionsStream.pStaging != nullptr || m_normalsStream.pStaging != nullptr ||
           m_recordsStream.pStaging != nullptr;
}

std::vector<MeshletScene::DynamicStreamView> MeshletScene::GetDynamicStreams() const
{
    std::vector<DynamicStreamView> streams;
    for (const DynamicStream* pStream : {&m_positionsStream, &m_normalsStream, &m_recordsStream})
    {
        if (pStream->pStaging == nullptr) continue;
        streams.push_back(
            DynamicStreamView{pStream->stagingName, pStream->deviceName, pStream->pDevice, pStream->pStaging.get()});
    }
    return streams;
}

size_t MeshletScene::GetPendingUploadBytes() const
{
    size_t bytes = 0;
    for (const DynamicStream* pStream : {&m_positionsStream, &m_normalsStream, &m_recordsStream})
    {
        for (const VkBufferCopy& region : pStream->pending) bytes += region.size;
    }
    return bytes;
}

void MeshletScene::RecordUploads(VkCommandBuffer commandBuffer)
{
    size_t bytes = 0;
    for (DynamicStream* pStream : {&m_positionsStream, &m_normalsStream, &m_recordsStream})
    {
        if (pStream->pStaging == nullptr || pStream->pending.empty()) continue;
        vkCmdCopyBuffer(commandBuffer, pStream->pStaging->buffer(), pStream->pDevice->buffer(),
                        static_cast<uint32_t>(pStream->pending.size()), pStream->pending.data());
        for (const VkBufferCopy& region : pStream->pending) bytes += region.size;
        pStream->pending.clear();
    }
    m_lastUploadBytes = bytes;
}
}  // namespace Muyo
