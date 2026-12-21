#pragma once
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <unordered_map>

#include "Material.h"
#include "MeshVertex.h"
#include "RenderResourceManager.h"
#include "UniformBuffer.h"
#include "VertexBuffer.h"
namespace Muyo
{
struct Mesh;

class MeshletSubmesh
{
public:
private:
    std::vector<Vertex> m_vVertices;          // All the vertices for the submesh
    std::vector<Index> m_vIndices;            // Index into the m_vVertices
                                              //
    std::vector<uint8_t> m_vTraingleIndices;  // Index into each meshlet
};
class Material;
class Submesh
{
public:
    Submesh(size_t nMeshIndex) : m_nMeshIndex(nMeshIndex) {}

    const Material& GetMaterial() const { return GetMaterialManager()->GetMaterial(GetMaterialIndex()); }

    void SetMeshIndex(uint32_t index) { m_nMeshIndex = index; }

    bool HasMaterial() const { return m_nMaterialIndex != std::numeric_limits<uint32_t>::max(); }

    size_t GetMeshIndex() const { return m_nMeshIndex; }

    size_t GetMaterialIndex() const { return m_nMaterialIndex; }

    void SetMaterialIndex(uint32_t index) { m_nMaterialIndex = index; }

    /// Record where this primitive came from so a renderer consumer can join a compiled `.muyomesh`
    /// package (whose MeshRecord carries the same source ids) back to its scene node.
    /// @param fileIndex Index of the glTF file in the order passed to `SceneManager::LoadScenesFromFiles`.
    /// @param meshIndex Index in that file's glTF `meshes` array.
    /// @param primitiveIndex Index of the primitive inside that glTF mesh.
    /// @param sourceHash FNV-1a 64 of the source file and its loaded buffers, matching
    ///        `MeshPackageHeader::sourceHash`; a package compiled from another file is rejected at join.
    void SetSource(uint32_t fileIndex, uint32_t meshIndex, uint32_t primitiveIndex, uint64_t sourceHash = 0)
    {
        m_nSourceFileIndex = fileIndex;
        m_nSourceMeshIndex = meshIndex;
        m_nSourcePrimitiveIndex = primitiveIndex;
        m_nSourceHash = sourceHash;
    }
    uint32_t GetSourceFileIndex() const { return m_nSourceFileIndex; }
    uint32_t GetSourceMeshIndex() const { return m_nSourceMeshIndex; }
    uint32_t GetSourcePrimitiveIndex() const { return m_nSourcePrimitiveIndex; }
    uint64_t GetSourceHash() const { return m_nSourceHash; }

private:
    uint32_t m_nMeshIndex = 0;  // Index in MeshResourceManager
    uint32_t m_nMaterialIndex = std::numeric_limits<uint32_t>::max();
    uint32_t m_nSourceFileIndex = std::numeric_limits<uint32_t>::max();
    uint32_t m_nSourceMeshIndex = std::numeric_limits<uint32_t>::max();
    uint32_t m_nSourcePrimitiveIndex = std::numeric_limits<uint32_t>::max();
    uint64_t m_nSourceHash = 0;
    Mesh* m_pMesh = nullptr;
};

// Simplify the types
using SubmeshList = std::vector<std::unique_ptr<Submesh>>;
using SubmeshListConstRef = const SubmeshList&;
class Geometry
{
public:
    Geometry(std::vector<std::unique_ptr<Submesh>>& submeshs)
    {
        for (auto& prim : submeshs)
        {
            m_vSubmeshes.push_back(std::move(prim));
        }
    }
    Geometry(std::unique_ptr<Submesh> pSubmesh) { m_vSubmeshes.push_back(std::move(pSubmesh)); }
    void appendSubmesh(std::unique_ptr<Submesh> pSubmesh) { m_vSubmeshes.push_back(std::move(pSubmesh)); }
    SubmeshListConstRef getSubmeshes() const { return m_vSubmeshes; }
    void SetWorldMatrix(const glm::mat4& mObjectToWorld)
    {
        assert(m_mWorldMatrixBuffer != nullptr);
        m_mWorldMatrixBuffer->SetData(mObjectToWorld);
        m_mWorldMatrix = mObjectToWorld;
    }

    const glm::mat4& GetWorldMatrix() const { return m_mWorldMatrix; }

    const UniformBuffer<glm::mat4>* GetWorldMatrixBuffer() const { return m_mWorldMatrixBuffer; }

    void SetWorldMatrixUniformBuffer(UniformBuffer<glm::mat4>* pWorldMatBuffer)
    {
        m_mWorldMatrixBuffer = pWorldMatBuffer;
    }

private:
    std::vector<std::unique_ptr<Submesh>> m_vSubmeshes;
    UniformBuffer<glm::mat4>* m_mWorldMatrixBuffer = nullptr;
    glm::mat4 m_mWorldMatrix = glm::mat4(1.0);  // Cached world matrix
};

class GeometryManager
{
public:
    std::vector<std::unique_ptr<Geometry>> vpGeometries;
    void Destroy() { vpGeometries.clear(); }
};

GeometryManager* GetGeometryManager();

}  // namespace Muyo
