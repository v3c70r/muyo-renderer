#pragma once
/// @file
/// @brief CPU/GPU data bridge from offline `.muyomesh` packages to the meshlet visibility path.
///
/// The offline compiler owns package validation and decoding (`muyo_assets`); this class is the runtime
/// consumer. It flattens one or more loaded packages into the renderer's GPU layout (positions as
/// `float4`, meshlet vertex indices, 3-byte-local-index triangles repacked to one `uint` each, GPU meshlet
/// records, instance world matrices and the candidate `(instance, meshlet)` list). `Upload()` creates the
/// persistent storage buffers; the visibility pass imports them into the render graph.
///
/// The candidate list is CPU-built scene metadata, not draw commands: culling and command generation
/// happen on the GPU in `meshletCull`. This is the same split as the existing submesh-culling path (one
/// `DrawSource` per submesh; the CPU never submits a draw per object).
///
/// Two optional streams ride along (#48, #49): a UV stream for the cut-out (AlphaMask) alpha test when
/// the scene has cut-out meshlets, and a normals stream when the consumer asks for it. Dynamic geometry
/// (#49) is declared before `Upload()` — a vertex range whose positions may be updated per frame and/or
/// meshlets marked dynamic — and then fed per frame through `UpdatePositions` / `UpdateNormals` /
/// `UpdateMeshletBounds`. Those write a host-visible staging buffer; `MeshletVisibilityPass` declares a
/// COPY node that lands the changed byte ranges in the GPU buffers ahead of that frame's cull.

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <vector>

#include "MeshPackage.h"
#include "RenderGraph/Meshlets.h"
#include "RenderResource.h"

namespace Muyo
{
/// Creation options for `MeshletScene`.
struct MeshletSceneCreateInfo
{
    /// Upload a per-vertex normals stream (`float4`: xyz normal, w = 1) beside the positions. The
    /// visibility pass does not read it; a consumer's resolve that wants smooth shading binds
    /// `GetNormalsBuffer()`. Off by default.
    bool bWithNormals = false;
};

/// Owns a meshlet scene and its GPU input buffers.
///
/// Lifecycle: build CPU data with `AddPackage`/`AddInstance`, declare any dynamic range
/// (`SetDynamicPositionRange`, `SetMeshletDynamic`), call `Upload()` once the device and allocator
/// exist, then import the buffers into the graph. The object must outlive any executed graph
/// that imports them. Packages are expected to be loaded through `Assets::LoadMeshPackage` /
/// `ParseMeshPackage`; the class re-checks the profile and range invariants the mesh shader relies on.
class MeshletScene
{
public:
    MeshletScene() = default;
    explicit MeshletScene(const MeshletSceneCreateInfo& createInfo);
    ~MeshletScene();
    MeshletScene(const MeshletScene&) = delete;
    MeshletScene& operator=(const MeshletScene&) = delete;

    /// Append one loaded package's geometry and mesh records. Adds no instances.
    /// @return Package index for `AddInstance`.
    /// @throws std::runtime_error when the package cannot be consumed by the 64v/126t mesh pipeline, has
    ///         inconsistent ranges or meshlet grouping, or `Upload()` already ran. A rejected package
    ///         leaves the scene unchanged.
    uint32_t AddPackage(const Assets::MeshPackage& package);

    /// Add one instance of one package mesh. Candidates are created for every meshlet in that mesh.
    /// @param packageIndex Value returned by `AddPackage`.
    /// @param meshIndex Index into the package's `meshes` (one per glTF primitive).
    /// @param world Instance-to-world transform.
    /// @throws std::runtime_error when `Upload()` already ran, the package/mesh index is out of range,
    ///         or the instance count would exceed the 24-bit visibility-buffer packing.
    void AddInstance(uint32_t packageIndex, uint32_t meshIndex, const glm::mat4& world);

    /// Add one instance for every mesh in a package, sharing `world`. Convenience for package-level
    /// tests and for a first bring-up whose glTF nodes have identity transforms.
    void AddPackageInstances(uint32_t packageIndex, const glm::mat4& world);

    /// Declare that the positions (and normals, when present) of vertices
    /// `[vertexOffset, vertexOffset + vertexCount)` may change every frame (#49). The range is the hull
    /// of every call. It fixes the size of the host-visible staging buffer, so it must be declared
    /// before `Upload()`; `UpdatePositions` outside the range is rejected.
    /// @throws std::runtime_error when `Upload()` already ran or the arguments are empty.
    void SetDynamicPositionRange(uint32_t vertexOffset, uint32_t vertexCount);

    /// Mark one meshlet dynamic (#49): its bounds come from the consumer, so culling keeps its sphere
    /// (`sphere` replaces the compiled one when given) and skips the rest-pose normal-cone test. Call
    /// before `Upload()`; a per-frame sphere then goes through `UpdateMeshletBounds`.
    /// @param meshletIndex Global meshlet index (`GetMeshletCount()` range).
    /// @param sphere Optional mesh-local sphere (xyz centre, w radius) covering the motion range; a
    ///        conservative sphere is the simplest way to keep a meshlet whose rest pose is outside the
    ///        frustum drawable while its animated vertices are inside.
    /// @throws std::runtime_error when `Upload()` already ran or the index is out of range.
    void SetMeshletDynamic(uint32_t meshletIndex, const std::optional<glm::vec4>& sphere = std::nullopt);

    /// Create the GPU input buffers. Requires the renderer device and memory allocator to be published.
    /// Call at most once, and perform all `AddPackage`/`AddInstance`/`SetDynamic*` calls before it: the
    /// GPU buffers and the pass's candidate count are snapshots and are not updated after upload.
    /// Allocates one dummy element for an empty instance/candidate list so the graph still has a valid
    /// buffer to import; `GetCandidateCount()` stays zero and the pass emits no draw.
    /// @throws std::runtime_error when no geometry has been added or `Upload()` was already called.
    void Upload();

    bool IsUploaded() const { return m_bUploaded; }

    uint32_t GetMeshletCount() const { return static_cast<uint32_t>(m_meshlets.size()); }
    uint32_t GetInstanceCount() const { return static_cast<uint32_t>(m_instances.size()); }
    uint32_t GetCandidateCount() const { return static_cast<uint32_t>(m_candidates.size()); }

    /// Queue a per-frame update of `count` positions from `vertexOffset` (#49). Writes the CPU copy and
    /// the staging buffer; the visibility pass's upload node copies exactly this byte range before the
    /// frame's cull. Topology is fixed; only positions move.
    ///
    /// Call between graph executes, for the frame about to run: the staging mirror is one buffer, so the
    /// previous frame's upload node must have completed (the app runs one frame in flight; a host with
    /// more needs one scene — or one staging set — per in-flight slot).
    /// @throws std::runtime_error before `Upload()`, without a declared dynamic range, or for a range
    ///         outside it or past the vertex count.
    void UpdatePositions(uint32_t vertexOffset, uint32_t count, const glm::vec4* positions);

    /// Queue a per-frame update of `count` normals from `vertexOffset` (#49), same contract as
    /// `UpdatePositions`. Requires the normals stream (`MeshletSceneCreateInfo::bWithNormals`).
    /// @throws std::runtime_error without a normals stream, before `Upload()`, or for a range outside
    ///         the declared dynamic range.
    void UpdateNormals(uint32_t vertexOffset, uint32_t count, const glm::vec4* normals);

    /// Queue a per-frame sphere (mesh-local, xyz centre, w radius) for a dynamic meshlet (#49), copied
    /// with the frame's uploads and read by that frame's cull.
    /// @throws std::runtime_error before `Upload()`, for an index out of range, or for a meshlet that
    ///         was not marked dynamic.
    void UpdateMeshletBounds(uint32_t meshletIndex, const glm::vec4& sphere);

    /// A dynamic stream the visibility pass's upload node copies: the device buffer, its staging
    /// mirror and the graph name to import the staging under.
    struct DynamicStreamView
    {
        const char* stagingName;
        const char* deviceName;
        RenderGraph::IGraphBuffer* pDevice;
        RenderGraph::IGraphBuffer* pStaging;
    };
    /// @return True when any dynamic stream has a staging buffer, so the pass must declare its upload
    ///         node before the cull.
    bool HasDynamicStreams() const;
    /// @return Every dynamic stream with a staging buffer; empty for a static scene, in which case the
    ///         pass declares no upload node.
    std::vector<DynamicStreamView> GetDynamicStreams() const;
    /// Record this frame's queued ranges as `vkCmdCopyBuffer` regions and clear the queue. Called by the
    /// pass's COPY node; the graph orders it before the cull and geometry nodes.
    void RecordUploads(VkCommandBuffer commandBuffer);
    /// @return Bytes the previous `RecordUploads` copied, positions + normals + records alike. The
    ///         cost guard for #49: it equals the changed ranges, never the whole buffer.
    size_t GetLastUploadBytes() const { return m_lastUploadBytes; }
    /// @return Bytes the queued (not yet recorded) ranges will copy.
    size_t GetPendingUploadBytes() const;

    // CPU views used by the visibility pass's CPU reference tests and by debug/benchmark counters.
    const std::vector<MeshletGpuRecord>& GetCpuMeshlets() const { return m_meshlets; }
    const std::vector<MeshletInstance>& GetCpuInstances() const { return m_instances; }
    const std::vector<MeshletDrawData>& GetCpuCandidates() const { return m_candidates; }
    const std::vector<glm::vec4>& GetCpuPositions() const { return m_positions; }
    const std::vector<glm::vec4>& GetCpuNormals() const { return m_normals; }
    const std::vector<glm::vec2>& GetCpuUvs() const { return m_uvs; }
    const std::vector<uint32_t>& GetCpuMeshletVertexIndices() const { return m_meshletVertexIndices; }
    const std::vector<uint32_t>& GetCpuMeshletTriangles() const { return m_meshletTriangles; }

    /// @return True when at least one candidate meshlet carries `MeshFlag::AlphaMask`, so the visibility
    ///         pass declares its cut-out node and needs an alpha mask texture and sampler.
    bool HasAlphaMaskMeshlets() const { return m_bHasAlphaMask; }
    /// @return Commands the cut-out stream must hold: one per `MESHLET_CUTOUT_MAX_TRIANGLES` slice of
    ///         every AlphaMask candidate. Zero without cut-out meshlets.
    uint32_t GetCutoutCommandCapacity() const { return m_cutoutCommandCapacity; }
    /// @return The declared dynamic vertex range as (offset, count); count is zero when none.
    glm::uvec2 GetDynamicPositionRange() const { return {m_dynamicVertexBase, m_dynamicVertexCount}; }

    // The graph imports these by non-const resource pointer; the scene still owns them for its lifetime.
    StorageBuffer<glm::vec4>* GetPositionsBuffer() const { return m_pPositions.get(); }
    StorageBuffer<glm::vec4>* GetNormalsBuffer() const { return m_pNormals.get(); }
    StorageBuffer<glm::vec2>* GetUvsBuffer() const { return m_pUvs.get(); }
    StorageBuffer<uint32_t>* GetMeshletVertexIndicesBuffer() const { return m_pMeshletVertexIndices.get(); }
    StorageBuffer<uint32_t>* GetMeshletTrianglesBuffer() const { return m_pMeshletTriangles.get(); }
    StorageBuffer<MeshletGpuRecord>* GetMeshletRecordsBuffer() const { return m_pMeshletRecords.get(); }
    StorageBuffer<MeshletDrawData>* GetCandidatesBuffer() const { return m_pCandidates.get(); }
    StorageBuffer<MeshletInstance>* GetInstancesBuffer() const { return m_pInstances.get(); }

private:
    struct MeshRange
    {
        uint32_t globalMeshIndex = 0;
        uint32_t meshletBase = 0;
        uint32_t meshletCount = 0;
        uint32_t materialIndex = 0;
    };
    struct PackageRange
    {
        uint32_t meshBase = 0;
        uint32_t meshCount = 0;
    };
    /// One updatable GPU stream: a staging mirror of the device buffer's element range `[base, base +
    /// count)` and the byte ranges (device offsets) queued for this frame's copy.
    struct DynamicStream
    {
        const char* stagingName = "";
        const char* deviceName = "";
        const char* debugName = "";
        RenderGraph::IGraphBuffer* pDevice = nullptr;
        std::unique_ptr<BufferResource> pStaging;
        size_t elementSize = 0;
        uint32_t baseElement = 0;
        uint32_t elementCount = 0;
        std::vector<VkBufferCopy> pending;
    };

    void QueueRange(DynamicStream& stream, size_t deviceOffset, size_t size, const void* pData);
    void CreateStaging(DynamicStream& stream, uint32_t baseElement, uint32_t elementCount, size_t elementSize,
                       const char* stagingName, const char* debugName);

    MeshletSceneCreateInfo m_createInfo;
    std::vector<glm::vec4> m_positions;
    std::vector<glm::vec4> m_normals;
    std::vector<glm::vec2> m_uvs;
    std::vector<uint32_t> m_meshletVertexIndices;
    std::vector<uint32_t> m_meshletTriangles;
    std::vector<MeshletGpuRecord> m_meshlets;
    std::vector<MeshletInstance> m_instances;
    std::vector<MeshletDrawData> m_candidates;
    std::vector<MeshRange> m_meshes;
    std::vector<PackageRange> m_packages;

    std::unique_ptr<StorageBuffer<glm::vec4>> m_pPositions;
    std::unique_ptr<StorageBuffer<glm::vec4>> m_pNormals;
    std::unique_ptr<StorageBuffer<glm::vec2>> m_pUvs;
    std::unique_ptr<StorageBuffer<uint32_t>> m_pMeshletVertexIndices;
    std::unique_ptr<StorageBuffer<uint32_t>> m_pMeshletTriangles;
    std::unique_ptr<StorageBuffer<MeshletGpuRecord>> m_pMeshletRecords;
    std::unique_ptr<StorageBuffer<MeshletDrawData>> m_pCandidates;
    std::unique_ptr<StorageBuffer<MeshletInstance>> m_pInstances;

    DynamicStream m_positionsStream;
    DynamicStream m_normalsStream;
    DynamicStream m_recordsStream;
    uint32_t m_dynamicVertexBase = 0;
    uint32_t m_dynamicVertexCount = 0;
    bool m_bAnyDynamicMeshlet = false;
    bool m_bHasAlphaMask = false;
    uint32_t m_cutoutCommandCapacity = 0;
    size_t m_lastUploadBytes = 0;
    bool m_bUploaded = false;
};
}  // namespace Muyo
