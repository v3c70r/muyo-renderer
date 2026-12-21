#pragma once
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <vector>

#include "Scene.h"

namespace tinygltf
{
class Node;
struct Mesh;
class Model;
}  // namespace tinygltf

namespace Muyo
{
class Geometry;
class GeometryManager;
class SceneNode;
class Scene;

class ISceneImporter
{
public:
    /// @param sSceneFile glTF/GLB file to import.
    /// @param sourceFileIndex Index of this file in a multi-file load; stored on every imported submesh
    ///        together with the glTF mesh/primitive indices so a compiled package can join back to nodes.
    virtual std::vector<Scene> ImportScene(const std::string& sSceneFile, std::uint32_t sourceFileIndex = 0) = 0;
};

/// Options that affect resource allocation while importing a scene, not its scene graph.
struct SceneImportOptions
{
    /// Maximum texture edge length after image loading, or 0 to keep the source resolution. The renderer
    /// still generates a full mip chain; this is the low-memory/quality knob for constrained devices.
    std::uint32_t maxTextureSize = 0;
    /// Decode and upload glTF material textures. The meshlet debug path only needs transforms, source
    /// ids and material alpha/transparency flags, so it disables texture loading to avoid decoding the
    /// whole scene's images before a resolve that does not sample them.
    bool loadTextures = true;
};

class GLTFImporter : public ISceneImporter
{
public:
    explicit GLTFImporter(SceneImportOptions options = {}) : m_options(options) {}

    // Import GLTF
    // Area lights are constructed from emissive geometries, hinted by their name
    // Rectangle light starts with LIGHT_RECT
    // Sphere light starts with LIGHT_SPHERE
    // tube light starts with LIGHT_TUBE
    std::vector<Scene> ImportScene(const std::string& sSceneFile, std::uint32_t sourceFileIndex = 0) override;

private:
    void CopyGLTFNode(SceneNode& sceneNode, const tinygltf::Node& gltfNode);
    void CopyGLTFNodeIterative(SceneNode&, const tinygltf::Node& gltfNode, const std::vector<tinygltf::Node>& vNodes);
    void ConstructGeometryNode(GeometrySceneNode& geomNode, const tinygltf::Mesh& mesh, const tinygltf::Model& model,
                               std::uint32_t sourceMeshIndex);

private:
    std::filesystem::path m_sceneFile;
    SceneImportOptions m_options;
    std::uint32_t m_nSourceFileIndex = 0;
    std::uint64_t m_nSourceHash = 0;
};

}  // namespace Muyo
