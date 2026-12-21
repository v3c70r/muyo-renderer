#include "MeshletSceneLoader.h"

#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Geometry.h"

namespace Muyo
{
namespace
{
[[noreturn]] void Fail(const std::string& message) { throw std::runtime_error("MeshletSceneLoader: " + message); }

uint64_t SourceKey(uint32_t meshIndex, uint32_t primitiveIndex)
{
    return (static_cast<uint64_t>(meshIndex) << 32) | static_cast<uint64_t>(primitiveIndex);
}

std::string FileLabel(std::span<const std::string> sourceLabels, size_t fileIndex)
{
    if (fileIndex < sourceLabels.size() && !sourceLabels[fileIndex].empty())
    {
        return "'" + sourceLabels[fileIndex] + "' (file " + std::to_string(fileIndex) + ")";
    }
    return "scene file " + std::to_string(fileIndex);
}

std::string HexHash(uint64_t hash)
{
    std::ostringstream stream;
    stream << "0x" << std::hex << hash;
    return stream.str();
}

struct ResolvedInstance
{
    uint32_t fileIndex = 0;
    uint32_t localMeshIndex = 0;
    glm::mat4 world{1.0F};
};
}  // namespace

MeshletSceneLoadStats LoadMeshletSceneFromDrawLists(MeshletScene& scene,
                                                    std::span<const Assets::MeshPackage* const> packagesBySourceFile,
                                                    const DrawLists& drawLists,
                                                    std::span<const std::string> sourceLabels)
{
    if (packagesBySourceFile.empty())
    {
        Fail("no meshlet packages were provided for the loaded scenes");
    }

    MeshletSceneLoadStats stats;
    stats.packageCount = static_cast<uint32_t>(packagesBySourceFile.size());

    // Validate packages and build each file's source-id -> package mesh lookup before mutating the
    // scene. A mismatched or missing package must leave the caller's scene untouched.
    std::vector<std::unordered_map<uint64_t, uint32_t>> sourceLookup(packagesBySourceFile.size());
    for (size_t fileIndex = 0; fileIndex < packagesBySourceFile.size(); ++fileIndex)
    {
        const Assets::MeshPackage* pPackage = packagesBySourceFile[fileIndex];
        if (pPackage == nullptr)
        {
            Fail("no package was loaded for " + FileLabel(sourceLabels, fileIndex));
        }
        auto& lookup = sourceLookup[fileIndex];
        lookup.reserve(pPackage->meshes.size());
        for (uint32_t meshIndex = 0; meshIndex < pPackage->meshes.size(); ++meshIndex)
        {
            const Assets::MeshRecord& mesh = pPackage->meshes[meshIndex];
            const uint64_t key = SourceKey(mesh.sourceMeshIndex, mesh.sourcePrimitiveIndex);
            if (!lookup.emplace(key, meshIndex).second)
            {
                Fail("package for " + FileLabel(sourceLabels, fileIndex) +
                     " contains duplicate source mesh/primitive ids (" + std::to_string(mesh.sourceMeshIndex) + ", " +
                     std::to_string(mesh.sourcePrimitiveIndex) + ")");
            }
        }
    }

    constexpr uint32_t kUnset = std::numeric_limits<uint32_t>::max();
    std::vector<ResolvedInstance> resolvedInstances;

    std::unordered_set<const SceneNode*> opaqueNodes;
    for (const SceneNode* pNode : drawLists.m_aDrawLists[DrawLists::DL_OPAQUE])
    {
        opaqueNodes.insert(pNode);
        const auto* pGeometryNode = static_cast<const GeometrySceneNode*>(pNode);
        const Geometry* pGeometry = pGeometryNode->GetGeometry();
        if (pGeometry == nullptr) continue;

        // GatherDrawLists() accumulates the node-to-world transform on its Geometry before this runs.
        const glm::mat4 world = pGeometry->GetWorldMatrix();
        for (const auto& pSubmesh : pGeometry->getSubmeshes())
        {
            if (pSubmesh->HasMaterial() && pSubmesh->GetMaterial().IsTransparent())
            {
                ++stats.skippedTransparentSubmeshes;
                continue;
            }

            const uint32_t sourceFile = pSubmesh->GetSourceFileIndex();
            const uint32_t sourceMesh = pSubmesh->GetSourceMeshIndex();
            const uint32_t sourcePrimitive = pSubmesh->GetSourcePrimitiveIndex();
            if (sourceFile == kUnset || sourceMesh == kUnset || sourcePrimitive == kUnset)
            {
                Fail("an opaque submesh has no source file/mesh/primitive identity");
            }
            if (sourceFile >= packagesBySourceFile.size())
            {
                Fail("submesh references " + FileLabel(sourceLabels, sourceFile) + " but only " +
                     std::to_string(packagesBySourceFile.size()) + " package(s) were provided");
            }
            const Assets::MeshPackage* pPackage = packagesBySourceFile[sourceFile];
            if (pPackage == nullptr)
            {
                Fail("no package was loaded for " + FileLabel(sourceLabels, sourceFile));
            }

            // Both sides carry the compiler's FNV-1a source hash when produced by the real importer and
            // compiler. A mismatch means the user paired the wrong package with this scene file.
            const uint64_t sourceHash = pSubmesh->GetSourceHash();
            if (sourceHash != 0 && pPackage->header.sourceHash != 0 && sourceHash != pPackage->header.sourceHash)
            {
                Fail("package for " + FileLabel(sourceLabels, sourceFile) + " has source hash " +
                     HexHash(pPackage->header.sourceHash) + " but the imported glTF has " + HexHash(sourceHash) +
                     "; compile the package from that file");
            }

            const auto found = sourceLookup[sourceFile].find(SourceKey(sourceMesh, sourcePrimitive));
            if (found == sourceLookup[sourceFile].end())
            {
                Fail("package for " + FileLabel(sourceLabels, sourceFile) + " has no mesh for source mesh " +
                     std::to_string(sourceMesh) + " primitive " + std::to_string(sourcePrimitive));
            }

            resolvedInstances.push_back(ResolvedInstance{sourceFile, found->second, world});
        }
    }

    // Transparent-only nodes never appear in DL_OPAQUE; count their omitted submeshes too so the stat
    // reports every transparent primitive the meshlet path did not draw. Mixed nodes were counted above.
    for (const SceneNode* pNode : drawLists.m_aDrawLists[DrawLists::DL_TRANSPARENT])
    {
        if (opaqueNodes.find(pNode) != opaqueNodes.end()) continue;
        const auto* pGeometryNode = static_cast<const GeometrySceneNode*>(pNode);
        const Geometry* pGeometry = pGeometryNode->GetGeometry();
        if (pGeometry == nullptr) continue;
        for (const auto& pSubmesh : pGeometry->getSubmeshes())
        {
            if (pSubmesh->HasMaterial() && pSubmesh->GetMaterial().IsTransparent())
            {
                ++stats.skippedTransparentSubmeshes;
            }
        }
    }

    // Validation passed: now commit packages and instances.
    std::vector<uint32_t> packageIndices;
    packageIndices.reserve(packagesBySourceFile.size());
    for (size_t fileIndex = 0; fileIndex < packagesBySourceFile.size(); ++fileIndex)
    {
        packageIndices.push_back(scene.AddPackage(*packagesBySourceFile[fileIndex]));
    }
    for (const ResolvedInstance& instance : resolvedInstances)
    {
        scene.AddInstance(packageIndices[instance.fileIndex], instance.localMeshIndex, instance.world);
        ++stats.instanceCount;
    }

    stats.meshletCount = scene.GetMeshletCount();
    stats.candidateCount = scene.GetCandidateCount();
    return stats;
}
}  // namespace Muyo
