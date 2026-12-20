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

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

#include "MeshPackage.h"
#include "RenderGraph/Meshlets.h"
#include "RenderResource.h"

namespace Muyo
{
/// Owns a meshlet scene and its GPU input buffers.
///
/// Lifecycle: build CPU data with `AddPackage`/`AddInstance`, call `Upload()` once the device and
/// allocator exist, then import the buffers into the graph. The object must outlive any executed graph
/// that imports them. Packages are expected to be loaded through `Assets::LoadMeshPackage` /
/// `ParseMeshPackage`; the class re-checks the profile and range invariants the mesh shader relies on.
class MeshletScene
{
public:
    MeshletScene() = default;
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

    /// Create the GPU input buffers. Requires the renderer device and memory allocator to be published.
    /// Call at most once, and perform all `AddPackage`/`AddInstance` calls before it: the GPU buffers
    /// and the pass's candidate count are snapshots and are not updated after upload.
    /// Allocates one dummy element for an empty instance/candidate list so the graph still has a valid
    /// buffer to import; `GetCandidateCount()` stays zero and the pass emits no draw.
    /// @throws std::runtime_error when no geometry has been added or `Upload()` was already called.
    void Upload();

    bool IsUploaded() const { return m_bUploaded; }

    uint32_t GetMeshletCount() const { return static_cast<uint32_t>(m_meshlets.size()); }
    uint32_t GetInstanceCount() const { return static_cast<uint32_t>(m_instances.size()); }
    uint32_t GetCandidateCount() const { return static_cast<uint32_t>(m_candidates.size()); }

    // CPU views used by the visibility pass's CPU reference tests and by debug/benchmark counters.
    const std::vector<MeshletGpuRecord>& GetCpuMeshlets() const { return m_meshlets; }
    const std::vector<MeshletInstance>& GetCpuInstances() const { return m_instances; }
    const std::vector<MeshletDrawData>& GetCpuCandidates() const { return m_candidates; }
    const std::vector<glm::vec4>& GetCpuPositions() const { return m_positions; }
    const std::vector<uint32_t>& GetCpuMeshletVertexIndices() const { return m_meshletVertexIndices; }
    const std::vector<uint32_t>& GetCpuMeshletTriangles() const { return m_meshletTriangles; }

    // The graph imports these by non-const resource pointer; the scene still owns them for its lifetime.
    StorageBuffer<glm::vec4>* GetPositionsBuffer() const { return m_pPositions.get(); }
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

    std::vector<glm::vec4> m_positions;
    std::vector<uint32_t> m_meshletVertexIndices;
    std::vector<uint32_t> m_meshletTriangles;
    std::vector<MeshletGpuRecord> m_meshlets;
    std::vector<MeshletInstance> m_instances;
    std::vector<MeshletDrawData> m_candidates;
    std::vector<MeshRange> m_meshes;
    std::vector<PackageRange> m_packages;

    std::unique_ptr<StorageBuffer<glm::vec4>> m_pPositions;
    std::unique_ptr<StorageBuffer<uint32_t>> m_pMeshletVertexIndices;
    std::unique_ptr<StorageBuffer<uint32_t>> m_pMeshletTriangles;
    std::unique_ptr<StorageBuffer<MeshletGpuRecord>> m_pMeshletRecords;
    std::unique_ptr<StorageBuffer<MeshletDrawData>> m_pCandidates;
    std::unique_ptr<StorageBuffer<MeshletInstance>> m_pInstances;
    bool m_bUploaded = false;
};
}  // namespace Muyo
