#include "SceneImporter.h"

#include <tiny_gltf_v3.h>

#include <cassert>
#include <fstream>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <memory>
#include <sstream>  // std::stringstream
#include <stdexcept>
#include <utility>
#include <vector>

#include "AssetHash.h"
#include "Geometry.h"
#include "LightSceneNode.h"
#include "Material.h"
#include "MeshResourceManager.h"
#include "RenderResourceManager.h"
#include "SceneImporter.h"
#include "TinygltfV3Compat.h"

namespace Muyo
{
namespace
{
/// glTF data is input: a malformed asset must fail in Release too, naming the file and what was wrong.
/// The asserts these replace were compiled out under NDEBUG, leaving the parse to read past a buffer
/// or to build the wrong vertex layout silently.
[[noreturn]] void ThrowGltf(const std::filesystem::path &sceneFile, const std::string &message)
{
    throw std::runtime_error("GLTFImporter: '" + sceneFile.string() + "': " + message);
}

void RequireGltf(bool condition, const std::filesystem::path &sceneFile, const std::string &message)
{
    if (!condition)
    {
        ThrowGltf(sceneFile, message);
    }
}

/// Validate the layout this importer requires for one vertex attribute: the component type, the stride
/// it hard-codes, and that the buffer covers the accessor's range. All four are asset data.
void RequireGltfAccessor(const tg3_accessor &accessor, const tg3_buffer_view &bufferView, const tg3_buffer &buffer,
                         const char *attribute, const char *typeName, int expectedType, size_t byteStride,
                         const std::filesystem::path &sceneFile)
{
    RequireGltf(accessor.type == expectedType, sceneFile, std::string(attribute) + " accessor type is not " + typeName);
    RequireGltf(accessor.component_type == TG3_COMPONENT_TYPE_FLOAT, sceneFile,
                std::string(attribute) + " accessor component type is not FLOAT");
    RequireGltf(bufferView.byte_stride == byteStride || bufferView.byte_stride == 0, sceneFile,
                std::string(attribute) + " bufferView stride is not " + std::to_string(byteStride));
    const std::uint64_t start = bufferView.byte_offset + accessor.byte_offset;
    const bool overflows = start < bufferView.byte_offset ||
                           accessor.count > (std::numeric_limits<std::uint64_t>::max() - start) / byteStride;
    RequireGltf(!overflows && buffer.data.count >= start + accessor.count * byteStride, sceneFile,
                std::string(attribute) + " buffer is shorter than the accessor range");
}

/// Mirrors the offline compiler's `SourceHash`: FNV-1a 64 over the source file bytes followed by every
/// loaded glTF buffer. Packages carry this in their header; the scene/package join compares it so passing
/// a package compiled from a different file fails instead of silently drawing that file's geometry.
std::uint64_t ComputeSourceHash(const std::filesystem::path &sceneFile, const tg3_model &model)
{
    std::ifstream input(sceneFile, std::ios::binary | std::ios::ate);
    if (!input)
    {
        throw std::runtime_error("GLTFImporter: cannot reopen '" + sceneFile.string() + "' to hash its source");
    }
    const std::streampos end = input.tellg();
    if (end < 0)
    {
        throw std::runtime_error("GLTFImporter: cannot determine the size of '" + sceneFile.string() + "'");
    }
    std::vector<std::uint8_t> sourceBytes(static_cast<std::size_t>(end));
    input.seekg(0);
    if (!sourceBytes.empty())
    {
        input.read(reinterpret_cast<char *>(sourceBytes.data()), static_cast<std::streamsize>(sourceBytes.size()));
    }
    if (!input)
    {
        throw std::runtime_error("GLTFImporter: cannot read '" + sceneFile.string() + "' to hash its source");
    }

    std::uint64_t hash =
        Assets::Detail::HashBytes(Assets::Detail::kFnv1aOffset, sourceBytes.data(), sourceBytes.size());
    for (std::uint32_t i = 0; i < model.buffers_count; ++i)
    {
        const tg3_buffer &buffer = model.buffers[i];
        if (buffer.data.count != 0 && buffer.data.data != nullptr)
        {
            hash = Assets::Detail::HashBytes(hash, buffer.data.data, static_cast<std::size_t>(buffer.data.count));
        }
    }
    return hash;
}

tg3_material MakeDefaultMaterial()
{
    tg3_material material{};
    static constexpr char kName[] = "default material";
    material.name = {kName, static_cast<std::uint32_t>(sizeof(kName) - 1)};
    static constexpr char kAlphaMode[] = "OPAQUE";
    material.alpha_mode = {kAlphaMode, static_cast<std::uint32_t>(sizeof(kAlphaMode) - 1)};
    material.pbr_metallic_roughness.base_color_factor[0] = 1.0;
    material.pbr_metallic_roughness.base_color_factor[1] = 1.0;
    material.pbr_metallic_roughness.base_color_factor[2] = 1.0;
    material.pbr_metallic_roughness.base_color_factor[3] = 1.0;
    material.pbr_metallic_roughness.metallic_factor = 1.0;
    material.pbr_metallic_roughness.roughness_factor = 1.0;
    material.pbr_metallic_roughness.base_color_texture.index = -1;
    material.pbr_metallic_roughness.metallic_roughness_texture.index = -1;
    material.normal_texture.index = -1;
    material.normal_texture.scale = 1.0;
    material.occlusion_texture.index = -1;
    material.occlusion_texture.strength = 1.0;
    material.emissive_texture.index = -1;
    return material;
}

std::pair<std::string, std::string> ResolveTexture(const tg3_model &model, int textureIndex,
                                                   const std::filesystem::path &sceneDir,
                                                   const std::filesystem::path &sceneFile, const char *label)
{
    RequireGltf(textureIndex >= 0 && static_cast<std::uint32_t>(textureIndex) < model.textures_count, sceneFile,
                std::string(label) + " texture index is outside the model");
    const tg3_texture &texture = model.textures[textureIndex];
    RequireGltf(texture.source >= 0 && static_cast<std::uint32_t>(texture.source) < model.images_count, sceneFile,
                std::string(label) + " texture has no valid image source");
    const std::string uri = Detail::Tg3String(model.images[texture.source].uri);
    return {(sceneDir / uri).string(), uri};
}
}  // namespace

std::vector<Scene> GLTFImporter::ImportScene(const std::string &sSceneFile, std::uint32_t sourceFileIndex)
{
    std::vector<Scene> res;
    m_sceneFile = std::filesystem::path(sSceneFile);
    m_nSourceFileIndex = sourceFileIndex;
    m_nSourceHash = 0;
    if (std::filesystem::exists(sSceneFile))
    {
        tinygltf3::Model model;
        tinygltf3::ErrorStack errors;
        tg3_parse_options parseOptions;
        tg3_parse_options_init(&parseOptions);
        parseOptions.images_as_is = 1;
        const std::string scenePath = sSceneFile;
        const tg3_error_code parseResult = tg3_parse_file(model.get(), errors.get(), scenePath.c_str(),
                                                          static_cast<std::uint32_t>(scenePath.size()), &parseOptions);
        // The loader's result is a file/library outcome, not an invariant: report the file and the
        // loader's own message rather than aborting on a bare assert (or proceeding empty in Release).
        if (parseResult != TG3_OK)
        {
            throw std::runtime_error("GLTFImporter: failed to load '" + sSceneFile +
                                     "': " + Detail::FormatTg3Errors(*errors.get(), parseResult));
        }
        const tg3_model &gltfModel = *model.get();
        m_nSourceHash = ComputeSourceHash(m_sceneFile, gltfModel);

        res.resize(gltfModel.scenes_count);
        for (size_t i = 0; i < gltfModel.scenes_count; i++)
        {
            const tg3_scene &tinyScene = gltfModel.scenes[i];
            SceneNode *pSceneRoot = res[i].GetRoot();
            res[i].SetName(Detail::Tg3String(tinyScene.name));
            // For each root node in scene
            for (std::uint32_t n = 0; n < tinyScene.nodes_count; ++n)
            {
                const int nNodeIdx = tinyScene.nodes[n];
                RequireGltf(nNodeIdx >= 0 && static_cast<std::uint32_t>(nNodeIdx) < gltfModel.nodes_count, m_sceneFile,
                            "scene references a node index outside the model");
                std::function<void(SceneNode **, const tg3_node &)> ConstructTreeFromGLTF =
                    [&](SceneNode **ppSceneNode, const tg3_node &gltfNode)
                {
                    // Copy current node. Owned until it is attached or the recursion succeeds: a
                    // malformed asset throws from ConstructGeometryNode, and with a raw `new` that
                    // exception unwound past the only pointer to the node (found by the sanitizer).
                    std::unique_ptr<SceneNode> pSceneNode;

                    if (gltfNode.mesh != -1)
                    {
                        RequireGltf(
                            gltfNode.mesh >= 0 && static_cast<std::uint32_t>(gltfNode.mesh) < gltfModel.meshes_count,
                            m_sceneFile, "node references a mesh index outside the model");
                        const tg3_mesh &mesh = gltfModel.meshes[gltfNode.mesh];
                        pSceneNode = std::make_unique<GeometrySceneNode>();
                        CopyGLTFNode(*pSceneNode, gltfNode);
                        ConstructGeometryNode(static_cast<GeometrySceneNode &>(*pSceneNode), mesh, gltfModel,
                                              static_cast<std::uint32_t>(gltfNode.mesh));
                    }
                    else if (gltfNode.light != -1)
                    {
                        // Check gltf Lights
                        // https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_lights_punctual/README.md
                        RequireGltf(
                            gltfNode.light >= 0 && static_cast<std::uint32_t>(gltfNode.light) < gltfModel.lights_count,
                            m_sceneFile, "node references a light index outside the model");
                        const tg3_light &light = gltfModel.lights[gltfNode.light];
                        const std::string lightType = Detail::Tg3String(light.type);

                        // TODO(#17): map the glTF `range` cutoff (`0` = unbounded) onto the point and
                        // spot lights' attenuation range; both keep LightSceneNode's 1000-unit default.
                        glm::vec3 lightColor(light.color[0], light.color[1], light.color[2]);
                        if (lightType == "point")
                        {
                            pSceneNode = std::make_unique<PointLightNode>(lightColor, (float)light.intensity);
                        }
                        else if (lightType == "spot")
                        {
                            pSceneNode = std::make_unique<SpotLightNode>(lightColor, (float)light.intensity,
                                                                         (float)light.spot.inner_cone_angle,
                                                                         (float)light.spot.outer_cone_angle);
                        }
                        else if (lightType == "directional")
                        {
                            pSceneNode = std::make_unique<DirectionalLightNode>(lightColor, (float)light.intensity);
                        }
                        else
                        {
                            ThrowGltf(m_sceneFile, "unsupported light type '" + lightType + "'");
                        }

                        CopyGLTFNode(*pSceneNode, gltfNode);
                    }
                    else
                    {
                        pSceneNode = std::make_unique<SceneNode>();
                        CopyGLTFNode(*pSceneNode, gltfNode);
                    }

                    // recursively copy children
                    for (std::uint32_t c = 0; c < gltfNode.children_count; ++c)
                    {
                        const int childIndex = gltfNode.children[c];
                        RequireGltf(childIndex >= 0 && static_cast<std::uint32_t>(childIndex) < gltfModel.nodes_count,
                                    m_sceneFile, "node references a child index outside the model");
                        SceneNode *pChild = nullptr;
                        const tg3_node &node = gltfModel.nodes[childIndex];
                        ConstructTreeFromGLTF(&(pChild), node);
                        pSceneNode->AppendChild(pChild);
                    }
                    *ppSceneNode = pSceneNode.release();
                };

                SceneNode *pSceneNode = nullptr;
                const tg3_node &gltfRootNode = gltfModel.nodes[nNodeIdx];

                ConstructTreeFromGLTF(&(pSceneNode), gltfRootNode);
                pSceneRoot->AppendChild(pSceneNode);
            }
        }
    }
    else
    {
        // A missing scene file is input, and it used to fall through this `if` into an empty scene
        // list - which surfaced far away as `SetData(nullptr)` inside the per-object upload, looking
        // like a render bug. Name the file and the working-directory requirement here instead.
        throw std::runtime_error("GLTFImporter: scene file '" + sSceneFile +
                                 "' does not exist. Tests load 'assets/...' relative to the working "
                                 "directory; run from the build directory with `assets/` linked.");
    }
    return res;
}

void GLTFImporter::CopyGLTFNode(SceneNode &sceneNode, const tg3_node &gltfNode)
{
    sceneNode.SetName(Detail::Tg3String(gltfNode.name));

    // Use matrix if it has transformation matrix
    if (gltfNode.has_matrix != 0)
    {
        glm::mat4 mMat(1.0);
        for (int i = 0; i < 4; i++)
        {
            for (int j = 0; j < 4; j++)
            {
                mMat[i][j] = static_cast<float>(gltfNode.matrix[i * 4 + j]);
            }
        }
        sceneNode.SetMatrix(mMat);
    }
    // Oterwise read translation, rotation and scaling to construct the matrix
    else
    {
        glm::vec3 vT(static_cast<float>(gltfNode.translation[0]), static_cast<float>(gltfNode.translation[1]),
                     static_cast<float>(gltfNode.translation[2]));

        glm::quat qR(1.0, 0.0, 0.0, 0.0);
        qR.x = static_cast<float>(gltfNode.rotation[0]);
        qR.y = static_cast<float>(gltfNode.rotation[1]);
        qR.z = static_cast<float>(gltfNode.rotation[2]);
        qR.w = static_cast<float>(gltfNode.rotation[3]);

        glm::vec3 vS(static_cast<float>(gltfNode.scale[0]), static_cast<float>(gltfNode.scale[1]),
                     static_cast<float>(gltfNode.scale[2]));

        glm::mat4 mMat(1.0);
        mMat = glm::translate(mMat, vT);
        glm::mat4 mR = glm::mat4_cast(qR);
        mMat = mMat * mR;
        mMat = glm::scale(mMat, vS);
        if (!Scene::IsMat4Valid(mMat))
        {
            ThrowGltf(m_sceneFile, "node '" + Detail::Tg3String(gltfNode.name) + "' has a non-finite transform");
        }
        sceneNode.SetMatrix(mMat);
    }
}

void GLTFImporter::ConstructGeometryNode(GeometrySceneNode &geomNode, const tg3_mesh &mesh, const tg3_model &model,
                                         std::uint32_t sourceMeshIndex)
{
    std::vector<std::unique_ptr<Submesh>> vSubmeshes;
    bool bIsMeshEmissive = false;

    // Keep track of local bounding box
    glm::vec3 vAABBMin(std::numeric_limits<float>::max());
    glm::vec3 vAABBMax(std::numeric_limits<float>::min());

    for (std::size_t primitiveIndex = 0; primitiveIndex < mesh.primitives_count; ++primitiveIndex)
    {
        const tg3_primitive &primitive = mesh.primitives[primitiveIndex];
        std::vector<glm::vec3> vPositions;
        std::vector<glm::vec2> vUV0s;
        std::vector<glm::vec2> vUV1s;
        std::vector<glm::vec3> vNormals;

        // vPositions
        {
            const int accessorIndex = Detail::FindTg3Attribute(primitive, "POSITION");
            RequireGltf(accessorIndex >= 0 && static_cast<std::uint32_t>(accessorIndex) < model.accessors_count,
                        m_sceneFile, "primitive has no valid POSITION attribute");
            const tg3_accessor &accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
            const tg3_buffer_view &bufferView = model.buffer_views[static_cast<std::size_t>(accessor.buffer_view)];
            const tg3_buffer &buffer = model.buffers[static_cast<std::size_t>(bufferView.buffer)];

            // Checked before the min/max read: a non-VEC3 accessor has fewer than three components,
            // so indexing [0..2] would read past the vector.
            RequireGltfAccessor(accessor, bufferView, buffer, "POSITION", "VEC3", TG3_TYPE_VEC3, 12, m_sceneFile);
            RequireGltf(accessor.min_values_count >= 3 && accessor.max_values_count >= 3, m_sceneFile,
                        "POSITION accessor has no three-component min/max");

            // Update min max value for this node
            const double *minValue = accessor.min_values;
            const double *maxValue = accessor.max_values;

            vAABBMin.x = std::min(vAABBMin.x, (float)minValue[0]);
            vAABBMin.y = std::min(vAABBMin.y, (float)minValue[1]);
            vAABBMin.z = std::min(vAABBMin.z, (float)minValue[2]);

            vAABBMax.x = std::max(vAABBMax.x, (float)maxValue[0]);
            vAABBMax.y = std::max(vAABBMax.y, (float)maxValue[1]);
            vAABBMax.z = std::max(vAABBMax.z, (float)maxValue[2]);

            // Hard code the buffer stride
            size_t nByteStride = 12;

            vPositions.resize(static_cast<std::size_t>(accessor.count));
            memcpy(vPositions.data(), buffer.data.data + bufferView.byte_offset + accessor.byte_offset,
                   static_cast<std::size_t>(accessor.count) * nByteStride);
        }
        // vNormals
        {
            const int accessorIndex = Detail::FindTg3Attribute(primitive, "NORMAL");
            RequireGltf(accessorIndex >= 0 && static_cast<std::uint32_t>(accessorIndex) < model.accessors_count,
                        m_sceneFile, "primitive has no valid NORMAL attribute");
            const tg3_accessor &accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
            const tg3_buffer_view &bufferView = model.buffer_views[static_cast<std::size_t>(accessor.buffer_view)];
            const tg3_buffer &buffer = model.buffers[static_cast<std::size_t>(bufferView.buffer)];

            RequireGltfAccessor(accessor, bufferView, buffer, "NORMAL", "VEC3", TG3_TYPE_VEC3, 12, m_sceneFile);
            size_t nByteStride = 12;

            vNormals.resize(static_cast<std::size_t>(accessor.count));
            memcpy(vNormals.data(), buffer.data.data + bufferView.byte_offset + accessor.byte_offset,
                   static_cast<std::size_t>(accessor.count) * nByteStride);
        }
        // vUV0s
        {
            const int accessorIndex = Detail::FindTg3Attribute(primitive, "TEXCOORD_0");
            if (accessorIndex >= 0)
            {
                RequireGltf(static_cast<std::uint32_t>(accessorIndex) < model.accessors_count, m_sceneFile,
                            "TEXCOORD_0 accessor index is outside the model");
                const tg3_accessor &accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
                const tg3_buffer_view &bufferView = model.buffer_views[static_cast<std::size_t>(accessor.buffer_view)];
                const tg3_buffer &buffer = model.buffers[static_cast<std::size_t>(bufferView.buffer)];

                RequireGltfAccessor(accessor, bufferView, buffer, "TEXCOORD_0", "VEC2", TG3_TYPE_VEC2, 8, m_sceneFile);
                size_t nByteStride = 8;
                vUV0s.resize(static_cast<std::size_t>(accessor.count));
                memcpy(vUV0s.data(), buffer.data.data + bufferView.byte_offset + accessor.byte_offset,
                       static_cast<std::size_t>(accessor.count) * nByteStride);
            }
            else
            {
                vUV0s.resize(vPositions.size());
                std::fill(vUV0s.begin(), vUV0s.end(), glm::vec2(0.0f, 0.0f));
            }
        }
        // vUV1s
        {
            const int accessorIndex = Detail::FindTg3Attribute(primitive, "TEXCOORD_1");
            if (accessorIndex >= 0)
            {
                RequireGltf(static_cast<std::uint32_t>(accessorIndex) < model.accessors_count, m_sceneFile,
                            "TEXCOORD_1 accessor index is outside the model");
                const tg3_accessor &accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
                const tg3_buffer_view &bufferView = model.buffer_views[static_cast<std::size_t>(accessor.buffer_view)];
                const tg3_buffer &buffer = model.buffers[static_cast<std::size_t>(bufferView.buffer)];

                RequireGltfAccessor(accessor, bufferView, buffer, "TEXCOORD_1", "VEC2", TG3_TYPE_VEC2, 8, m_sceneFile);
                size_t nByteStride = 8;
                vUV1s.resize(static_cast<std::size_t>(accessor.count));
                memcpy(vUV1s.data(), buffer.data.data + bufferView.byte_offset + accessor.byte_offset,
                       static_cast<std::size_t>(accessor.count) * nByteStride);
            }
            else
            {
                // Use UV0 as UV1 if UV1 doesn't exist
                vUV1s = vUV0s;
            }
        }

        RequireGltf(vUV0s.size() == vPositions.size(), m_sceneFile, "TEXCOORD_0 count does not match POSITION count");
        RequireGltf(vNormals.size() == vPositions.size(), m_sceneFile, "NORMAL count does not match POSITION count");
        std::vector<Vertex> vVertices(vUV0s.size());
        for (size_t i = 0; i < vVertices.size(); i++)
        {
            Vertex &vertex = vVertices[i];
            {
                glm::vec4 pos(vPositions[i], 1.0);
                vertex.pos = pos;
                glm::vec4 normal(vNormals[i], 1.0);
                vertex.normal = normal;
                vertex.textureCoord = {vUV0s[i].x, vUV0s[i].y, vUV1s[i].x, vUV1s[i].y};
            }
        }
        // Indices
        std::vector<Index> vIndices;
        {
            RequireGltf(primitive.indices >= 0 && static_cast<std::uint32_t>(primitive.indices) < model.accessors_count,
                        m_sceneFile, "primitive has no valid index accessor");
            const tg3_accessor &accessor = model.accessors[static_cast<std::size_t>(primitive.indices)];
            const tg3_buffer_view &bufferView = model.buffer_views[static_cast<std::size_t>(accessor.buffer_view)];
            const tg3_buffer &buffer = model.buffers[static_cast<std::size_t>(bufferView.buffer)];
            // Convert indices to unsigned int
            vIndices.resize(static_cast<std::size_t>(accessor.count));
            if (accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_INT)
            {
                memcpy(vIndices.data(), buffer.data.data + bufferView.byte_offset + accessor.byte_offset,
                       static_cast<std::size_t>(accessor.count) * sizeof(Index));
            }
            else if (accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_SHORT)
            {
                // Convert short index to index

                const unsigned short *pData = reinterpret_cast<const unsigned short *>(
                    buffer.data.data + bufferView.byte_offset + accessor.byte_offset);
                for (std::size_t i = 0; i < static_cast<std::size_t>(accessor.count); i++)
                {
                    vIndices[i] = (uint32_t)pData[i];
                }
            }
            else
            {
                ThrowGltf(m_sceneFile, "unsupported index component type " + std::to_string(accessor.component_type));
            }
        }

        // Construct primitive name
        size_t nMeshIndex = GetMeshResourceManager()->AppendMesh(vVertices, vIndices);
        vSubmeshes.emplace_back(std::make_unique<Submesh>(nMeshIndex));
        vSubmeshes.back()->SetSource(m_nSourceFileIndex, sourceMeshIndex, static_cast<std::uint32_t>(primitiveIndex),
                                     m_nSourceHash);

        //  =========Material
        //
        // Use default material if primitive has no material
        tg3_material defaultMaterial = MakeDefaultMaterial();
        const tg3_material *gltfMaterialPtr = &defaultMaterial;
        if (primitive.material > -1)
        {
            RequireGltf(static_cast<std::uint32_t>(primitive.material) < model.materials_count, m_sceneFile,
                        "primitive references a material index outside the model");
            gltfMaterialPtr = &model.materials[static_cast<std::size_t>(primitive.material)];
        }
        const tg3_material &gltfMaterial = *gltfMaterialPtr;
        const std::string materialName = Detail::Tg3String(gltfMaterial.name);

        bool bIsMaterialInitialized = GetMaterialManager()->HasMaterial(materialName);
        Material &material = GetMaterialManager()->GetOrCreateMaterial(materialName);

        if (!bIsMaterialInitialized)
        {
            const std::filesystem::path sceneDir = m_sceneFile.parent_path();

            // Load material textures

            std::array<uint32_t, Material::TEX_COUNT> aUVIndices;
            std::fill(aUVIndices.begin(), aUVIndices.end(), 0);

            // Albedo
            std::string sAlbedoTexPath = "assets/Materials/white5x5.png";
            std::string sAlbedoTexName = "defaultAlbedo";
            if (gltfMaterial.pbr_metallic_roughness.base_color_texture.index != -1)
            {
                aUVIndices[Material::TEX_ALBEDO] =
                    static_cast<uint32_t>(gltfMaterial.pbr_metallic_roughness.base_color_texture.tex_coord);
                const auto texture = ResolveTexture(model, gltfMaterial.pbr_metallic_roughness.base_color_texture.index,
                                                    sceneDir, m_sceneFile, "base color");
                sAlbedoTexPath = texture.first;
                sAlbedoTexName = texture.second;
            }

            // Metalness
            std::string sMetalnessTexPath = "assets/Materials/white5x5.png";
            std::string sMetalnessTexName = "defaultMetalness";
            if (gltfMaterial.pbr_metallic_roughness.metallic_roughness_texture.index != -1)
            {
                aUVIndices[Material::TEX_METALNESS] =
                    static_cast<uint32_t>(gltfMaterial.pbr_metallic_roughness.metallic_roughness_texture.tex_coord);
                const auto texture =
                    ResolveTexture(model, gltfMaterial.pbr_metallic_roughness.metallic_roughness_texture.index,
                                   sceneDir, m_sceneFile, "metallic-roughness");
                sMetalnessTexPath = texture.first;
                sMetalnessTexName = texture.second;
            }

            // Normal
            std::string sNormalTexPath = "assets/Materials/black5x5.png";
            std::string sNormalTexName = "defaultNormal";
            if (gltfMaterial.normal_texture.index != -1)
            {
                aUVIndices[Material::TEX_NORMAL] = static_cast<uint32_t>(gltfMaterial.normal_texture.tex_coord);
                const auto texture =
                    ResolveTexture(model, gltfMaterial.normal_texture.index, sceneDir, m_sceneFile, "normal");
                sNormalTexPath = texture.first;
                sNormalTexName = texture.second;
            }

            // Roughness
            std::string sRoughnessTexPath = "assets/Materials/white5x5.png";
            std::string sRoughnessTexName = "defaultRoughness";
            if (gltfMaterial.pbr_metallic_roughness.metallic_roughness_texture.index != -1)
            {
                aUVIndices[Material::TEX_ROUGHNESS] =
                    static_cast<uint32_t>(gltfMaterial.pbr_metallic_roughness.metallic_roughness_texture.tex_coord);
                const auto texture =
                    ResolveTexture(model, gltfMaterial.pbr_metallic_roughness.metallic_roughness_texture.index,
                                   sceneDir, m_sceneFile, "metallic-roughness");
                sRoughnessTexPath = texture.first;
                sRoughnessTexName = texture.second;
            }

            // Occulution
            std::string sOcclusionTexPath = "assets/Materials/white5x5.png";
            std::string sOcclusionTexName = "defaultOcclusion";
            if (gltfMaterial.occlusion_texture.index != -1)
            {
                aUVIndices[Material::TEX_AO] = static_cast<uint32_t>(gltfMaterial.occlusion_texture.tex_coord);
                const auto texture =
                    ResolveTexture(model, gltfMaterial.occlusion_texture.index, sceneDir, m_sceneFile, "occlusion");
                sOcclusionTexPath = texture.first;
                sOcclusionTexName = texture.second;
            }

            // Emissive
            std::string sEmissiveTexPath = "assets/Materials/white5x5.png";
            std::string sEmissiveTexName = "defaultEmissive";
            if (gltfMaterial.emissive_texture.index != -1)
            {
                aUVIndices[Material::TEX_EMISSIVE] = static_cast<uint32_t>(gltfMaterial.emissive_texture.tex_coord);
                const auto texture =
                    ResolveTexture(model, gltfMaterial.emissive_texture.index, sceneDir, m_sceneFile, "emissive");
                sEmissiveTexPath = texture.first;
                sEmissiveTexName = texture.second;
            }

            const glm::vec3 vEmissiveFactors((float)gltfMaterial.emissive_factor[0],
                                             (float)gltfMaterial.emissive_factor[1],
                                             (float)gltfMaterial.emissive_factor[2]);

            bIsMeshEmissive = (vEmissiveFactors != glm::vec3(0.0f));

            if (bIsMeshEmissive)
            {
                // Mesh is possibly a light source
                if (geomNode.GetName().starts_with("LIGHT_RECT"))
                {
                    geomNode.SetLightSourceType(GeometryLightSourceType::AREA);
                }
                else if (geomNode.GetName().starts_with("LIGHT_TUBE"))
                {
                    geomNode.SetLightSourceType(GeometryLightSourceType::TUBE);
                }
                else if (geomNode.GetName().starts_with("LIGHT_SPHERE"))
                {
                    geomNode.SetLightSourceType(GeometryLightSourceType::SPHERE);
                }
            }

            // PBR factors
            PBRMaterial pbrMaterial = {
                glm::vec4((float)gltfMaterial.pbr_metallic_roughness.base_color_factor[0],
                          (float)gltfMaterial.pbr_metallic_roughness.base_color_factor[1],
                          (float)gltfMaterial.pbr_metallic_roughness.base_color_factor[2],
                          (float)gltfMaterial.pbr_metallic_roughness.base_color_factor[3]),  // Base Color
                (float)gltfMaterial.pbr_metallic_roughness.roughness_factor,                 // Roughness
                (float)gltfMaterial.pbr_metallic_roughness.metallic_factor,                  // Metallic
                {aUVIndices[0], aUVIndices[1],                                               // UVs
                 aUVIndices[2], aUVIndices[3], aUVIndices[4], aUVIndices[5]},
                {vEmissiveFactors.x, vEmissiveFactors.y, vEmissiveFactors.z},
                {0, 0, 0, 0, 0, 0}};

            if (m_options.loadTextures)
            {
                material.SetMaterialParameterFactors(pbrMaterial, materialName)
                    .LoadTexture(Material::TEX_ALBEDO, sAlbedoTexPath, sAlbedoTexName, m_options.maxTextureSize)
                    .LoadTexture(Material::TEX_NORMAL, sNormalTexPath, sNormalTexName, m_options.maxTextureSize)
                    .LoadTexture(Material::TEX_METALNESS, sMetalnessTexPath, sMetalnessTexName,
                                 m_options.maxTextureSize)
                    .LoadTexture(Material::TEX_ROUGHNESS, sRoughnessTexPath, sRoughnessTexName,
                                 m_options.maxTextureSize)
                    .LoadTexture(Material::TEX_AO, sOcclusionTexPath, sOcclusionTexName, m_options.maxTextureSize)
                    .LoadTexture(Material::TEX_EMISSIVE, sEmissiveTexPath, sEmissiveTexName, m_options.maxTextureSize);
            }
            else
            {
                // Keep factors and the transparency classification; textures stay at their default ids.
                material.SetMaterialParameterFactors(pbrMaterial, materialName);
            }

            // `pbrMaterial` is fully initialised by the braced initialiser above, so this only needs to
            // hand its texture ids to the material. The `memcpy(&pbrMaterial, &pbrMaterial, ...)` that used
            // to sit here was a self-copy - a no-op that warned `-Wrestrict` in every configuration (#121).
            material.FillPbrTextureIndices(pbrMaterial.textureIds);

            const std::string alphaMode = Detail::Tg3String(gltfMaterial.alpha_mode);
            if (alphaMode != "OPAQUE")
            {
                RequireGltf(alphaMode == "BLEND", m_sceneFile, "unsupported alpha mode '" + alphaMode + "'");
                material.SetTransparent();
            }
            if (gltfMaterial.double_sided != 0)
            {
                // The heap G-buffer pipeline currently uses CullMode::NONE, so every material is
                // already drawn double-sided; there is nothing to switch in this pass. The offline
                // package compiler records the flag per meshlet for the culling/RT path (#31).
            }
        }

        vSubmeshes.back()->SetMaterialIndex(material.GetMaterialIndex());
    }
    Geometry *pGeometry = new Geometry(vSubmeshes);
    geomNode.SetAABB({vAABBMin, vAABBMax});
    // Setup world transformation uniform buffer object
    // Use pointer address as string
    std::stringstream ss;
    ss << static_cast<void *>(pGeometry);
    auto *worldMatBuffer = GetRenderResourceManager()->GetUniformBuffer<glm::mat4>(ss.str());
    pGeometry->SetWorldMatrixUniformBuffer(worldMatBuffer);
    pGeometry->SetWorldMatrix(glm::mat4(1.0));
    GetGeometryManager()->vpGeometries.emplace_back(pGeometry);
    geomNode.SetGeometry(pGeometry);
    if (bIsMeshEmissive)
    {
        geomNode.SetEmissive();
    }
}

}  // namespace Muyo
