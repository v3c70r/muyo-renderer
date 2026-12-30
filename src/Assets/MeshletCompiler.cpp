#include "MeshletCompiler.h"

#include <meshoptimizer.h>
#include <tiny_gltf_v3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "AssetHash.h"
#include "TinygltfV3Compat.h"

namespace Muyo::Assets
{
namespace
{
constexpr float kFlexibleConeWeight = 0.25F;
constexpr float kFlexibleSplitFactor = 2.0F;
constexpr float kSpatialFillWeight = 0.5F;

[[noreturn]] void ThrowCompile(const std::filesystem::path &source, const std::string &message)
{
    throw std::runtime_error("MeshletCompiler: '" + source.string() + "': " + message);
}

std::vector<std::uint8_t> ReadSourceBytes(const std::filesystem::path &source)
{
    std::ifstream input(source, std::ios::binary | std::ios::ate);
    if (!input)
    {
        throw std::runtime_error("MeshletCompiler: cannot open '" + source.string() + "'");
    }
    const std::streampos end = input.tellg();
    if (end < 0)
    {
        throw std::runtime_error("MeshletCompiler: cannot determine size of '" + source.string() + "'");
    }
    input.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
    if (!bytes.empty())
    {
        input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!input)
        {
            throw std::runtime_error("MeshletCompiler: failed while reading '" + source.string() + "'");
        }
    }
    return bytes;
}

std::string Context(std::size_t meshIndex, std::size_t primitiveIndex)
{
    return "mesh " + std::to_string(meshIndex) + " primitive " + std::to_string(primitiveIndex);
}

std::size_t TypeComponentCount(int type)
{
    switch (type)
    {
        case TG3_TYPE_SCALAR:
            return 1;
        case TG3_TYPE_VEC2:
            return 2;
        case TG3_TYPE_VEC3:
            return 3;
        case TG3_TYPE_VEC4:
            return 4;
        default:
            return 0;
    }
}

std::size_t ComponentByteSize(int componentType)
{
    switch (componentType)
    {
        case TG3_COMPONENT_TYPE_BYTE:
        case TG3_COMPONENT_TYPE_UNSIGNED_BYTE:
            return 1;
        case TG3_COMPONENT_TYPE_SHORT:
        case TG3_COMPONENT_TYPE_UNSIGNED_SHORT:
            return 2;
        case TG3_COMPONENT_TYPE_UNSIGNED_INT:
        case TG3_COMPONENT_TYPE_FLOAT:
            return 4;
        default:
            return 0;
    }
}

struct AccessorView
{
    const std::uint8_t *first = nullptr;
    std::size_t stride = 0;
    std::size_t count = 0;
    std::size_t components = 0;
    int componentType = -1;
    int type = -1;
    bool normalized = false;
};

AccessorView OpenAccessor(const tg3_model &model, int accessorIndex, const std::string &label)
{
    if (accessorIndex < 0 || static_cast<std::uint32_t>(accessorIndex) >= model.accessors_count)
    {
        throw std::runtime_error(label + " attribute accessor index is out of range");
    }
    const tg3_accessor &accessor = model.accessors[static_cast<std::size_t>(accessorIndex)];
    if (accessor.sparse.is_sparse != 0)
    {
        throw std::runtime_error(label + " uses a sparse accessor, which the mesh package does not support");
    }
    if (accessor.buffer_view < 0 || static_cast<std::uint32_t>(accessor.buffer_view) >= model.buffer_views_count)
    {
        throw std::runtime_error(label + " has no bufferView");
    }
    const std::size_t components = TypeComponentCount(accessor.type);
    if (components == 0)
    {
        throw std::runtime_error(label + " has an unsupported accessor type");
    }
    const std::size_t componentBytes = ComponentByteSize(accessor.component_type);
    if (componentBytes == 0)
    {
        throw std::runtime_error(label + " has an unsupported component type");
    }
    const tg3_buffer_view &view = model.buffer_views[static_cast<std::size_t>(accessor.buffer_view)];
    if (view.buffer < 0 || static_cast<std::uint32_t>(view.buffer) >= model.buffers_count)
    {
        throw std::runtime_error(label + " bufferView has no valid buffer");
    }
    const tg3_buffer &buffer = model.buffers[static_cast<std::size_t>(view.buffer)];
    if (view.byte_offset > buffer.data.count || view.byte_length > buffer.data.count - view.byte_offset)
    {
        throw std::runtime_error(label + " bufferView lies outside its buffer");
    }
    if (accessor.byte_offset > view.byte_length)
    {
        throw std::runtime_error(label + " accessor lies outside its bufferView");
    }

    const std::size_t elementSize = components * componentBytes;
    std::size_t stride = view.byte_stride == 0 ? elementSize : view.byte_stride;
    if (stride < elementSize)
    {
        throw std::runtime_error(label + " bufferView byteStride is smaller than an element");
    }
    if ((stride % componentBytes) != 0)
    {
        throw std::runtime_error(label + " bufferView byteStride is not aligned to its component size");
    }

    std::uint64_t accessorEnd = accessor.byte_offset;
    if (accessor.count > 1)
    {
        if (stride > (std::numeric_limits<std::uint64_t>::max() - elementSize) / (accessor.count - 1))
        {
            throw std::runtime_error(label + " accessor byte range overflows");
        }
        accessorEnd += static_cast<std::uint64_t>(accessor.count - 1) * stride + elementSize;
    }
    else if (accessor.count == 1)
    {
        accessorEnd += elementSize;
    }
    if (accessorEnd > view.byte_length)
    {
        throw std::runtime_error(label + " accessor range is larger than its bufferView");
    }

    AccessorView result;
    result.first = buffer.data.data + view.byte_offset + accessor.byte_offset;
    result.stride = stride;
    result.count = static_cast<std::size_t>(accessor.count);
    result.components = components;
    result.componentType = accessor.component_type;
    result.type = accessor.type;
    result.normalized = accessor.normalized != 0;
    return result;
}

std::vector<std::array<float, 4>> ReadFloatAccessor(const tg3_model &model, int accessorIndex, int expectedType,
                                                    std::size_t expectedComponents, const std::string &label)
{
    const AccessorView view = OpenAccessor(model, accessorIndex, label);
    if (view.componentType != TG3_COMPONENT_TYPE_FLOAT)
    {
        throw std::runtime_error(label + " must be FLOAT");
    }
    if (view.type != expectedType || view.components != expectedComponents)
    {
        throw std::runtime_error(label + " accessor has the wrong type");
    }
    std::vector<std::array<float, 4>> values(view.count);
    for (std::size_t i = 0; i < view.count; ++i)
    {
        std::array<float, 4> value{};
        std::memcpy(value.data(), view.first + i * view.stride, expectedComponents * sizeof(float));
        values[i] = value;
    }
    return values;
}

std::vector<std::array<float, 4>> ReadColorAccessor(const tg3_model &model, int accessorIndex, const std::string &label)
{
    const AccessorView view = OpenAccessor(model, accessorIndex, label);
    if (view.type != TG3_TYPE_VEC3 && view.type != TG3_TYPE_VEC4)
    {
        throw std::runtime_error(label + " must be VEC3 or VEC4");
    }
    const bool integer = view.componentType == TG3_COMPONENT_TYPE_UNSIGNED_BYTE ||
                         view.componentType == TG3_COMPONENT_TYPE_UNSIGNED_SHORT;
    if (view.componentType != TG3_COMPONENT_TYPE_FLOAT && !integer)
    {
        throw std::runtime_error(label + " must be FLOAT or normalized unsigned integer");
    }
    if (integer && !view.normalized)
    {
        throw std::runtime_error(label + " integer data must be normalized");
    }
    const float integerScale = view.componentType == TG3_COMPONENT_TYPE_UNSIGNED_BYTE ? 1.0F / 255.0F : 1.0F / 65535.0F;
    std::vector<std::array<float, 4>> values(view.count);
    for (std::size_t i = 0; i < view.count; ++i)
    {
        const std::uint8_t *element = view.first + i * view.stride;
        std::array<float, 4> value{1.0F, 1.0F, 1.0F, 1.0F};
        for (std::size_t c = 0; c < view.components; ++c)
        {
            if (view.componentType == TG3_COMPONENT_TYPE_FLOAT)
            {
                float component = 0.0F;
                std::memcpy(&component, element + c * sizeof(float), sizeof(float));
                value[c] = component;
            }
            else if (view.componentType == TG3_COMPONENT_TYPE_UNSIGNED_BYTE)
            {
                value[c] = static_cast<float>(element[c]) * integerScale;
            }
            else
            {
                std::uint16_t component = 0;
                std::memcpy(&component, element + c * sizeof(std::uint16_t), sizeof(component));
                value[c] = static_cast<float>(component) * integerScale;
            }
        }
        values[i] = value;
    }
    return values;
}

std::vector<std::uint32_t> ReadIndexAccessor(const tg3_model &model, int accessorIndex, const std::string &label)
{
    const AccessorView view = OpenAccessor(model, accessorIndex, label);
    if (view.type != TG3_TYPE_SCALAR || view.components != 1)
    {
        throw std::runtime_error(label + " accessor must be SCALAR");
    }
    if (view.componentType != TG3_COMPONENT_TYPE_UNSIGNED_BYTE &&
        view.componentType != TG3_COMPONENT_TYPE_UNSIGNED_SHORT &&
        view.componentType != TG3_COMPONENT_TYPE_UNSIGNED_INT)
    {
        throw std::runtime_error(label + " must be an unsigned integer");
    }
    std::vector<std::uint32_t> indices(view.count);
    for (std::size_t i = 0; i < view.count; ++i)
    {
        const std::uint8_t *element = view.first + i * view.stride;
        if (view.componentType == TG3_COMPONENT_TYPE_UNSIGNED_BYTE)
        {
            indices[i] = element[0];
        }
        else if (view.componentType == TG3_COMPONENT_TYPE_UNSIGNED_SHORT)
        {
            std::uint16_t value = 0;
            std::memcpy(&value, element, sizeof(value));
            indices[i] = value;
        }
        else
        {
            std::uint32_t value = 0;
            std::memcpy(&value, element, sizeof(value));
            indices[i] = value;
        }
    }
    return indices;
}

std::uint32_t MaterialFlags(const tg3_model &model, int materialIndex, const std::string &context)
{
    if (materialIndex < 0)
    {
        return 0;
    }
    if (static_cast<std::uint32_t>(materialIndex) >= model.materials_count)
    {
        throw std::runtime_error(context + " material index is out of range");
    }
    const tg3_material &material = model.materials[static_cast<std::size_t>(materialIndex)];
    std::uint32_t flags = material.double_sided != 0 ? ToBits(MeshFlag::DoubleSided) : 0;
    if (tg3_str_equals_cstr(material.alpha_mode, "MASK"))
    {
        flags |= ToBits(MeshFlag::AlphaMask);
    }
    else if (tg3_str_equals_cstr(material.alpha_mode, "BLEND"))
    {
        flags |= ToBits(MeshFlag::AlphaBlend);
    }
    else if (material.alpha_mode.len != 0 && !tg3_str_equals_cstr(material.alpha_mode, "OPAQUE"))
    {
        throw std::runtime_error(context + " has unsupported alphaMode '" +
                                 Muyo::Detail::Tg3String(material.alpha_mode) + "'");
    }
    return flags;
}

std::uint32_t MinTrianglesForProfile(const MeshletBuildOptions &options)
{
    return std::max(1U, options.maxTriangles / 4U);
}

void AppendTrianglePartition(const MeshletBuildOptions &options, std::size_t meshIndex, std::uint32_t materialIndex,
                             std::uint32_t flags, const std::string &context,
                             const std::vector<MeshPackageVertex> &localVertices,
                             const std::vector<std::uint32_t> &localIndices, std::uint32_t globalVertexOffset,
                             MeshPackage &package)
{
    const std::uint32_t minTriangles = MinTrianglesForProfile(options);
    const std::size_t maxMeshlets = meshopt_buildMeshletsBound(localIndices.size(), options.maxVertices, minTriangles);
    if (maxMeshlets == 0)
    {
        throw std::runtime_error(context + " meshoptimizer cannot bound its meshlets");
    }
    std::vector<meshopt_Meshlet> meshlets(maxMeshlets);
    std::vector<unsigned int> meshletVertices(localIndices.size());
    std::vector<unsigned char> meshletTriangles(localIndices.size());

    std::size_t meshletCount = 0;
    const float *positions = reinterpret_cast<const float *>(localVertices.data());
    if (options.mode == MeshletBuildMode::Spatial)
    {
        meshletCount = meshopt_buildMeshletsSpatial(
            meshlets.data(), meshletVertices.data(), meshletTriangles.data(), localIndices.data(), localIndices.size(),
            positions, localVertices.size(), sizeof(MeshPackageVertex), options.maxVertices, minTriangles,
            options.maxTriangles, kSpatialFillWeight);
    }
    else
    {
        meshletCount = meshopt_buildMeshletsFlex(
            meshlets.data(), meshletVertices.data(), meshletTriangles.data(), localIndices.data(), localIndices.size(),
            positions, localVertices.size(), sizeof(MeshPackageVertex), options.maxVertices, minTriangles,
            options.maxTriangles, kFlexibleConeWeight, kFlexibleSplitFactor);
    }
    if (meshletCount == 0)
    {
        throw std::runtime_error(context + " meshlet builder produced no meshlets for a non-empty primitive");
    }

    const std::size_t meshletStart = package.meshlets.size();
    std::uint64_t emittedTriangles = 0;
    for (std::size_t m = 0; m < meshletCount; ++m)
    {
        meshopt_Meshlet &meshlet = meshlets[m];
        meshopt_optimizeMeshletLevel(meshletVertices.data() + meshlet.vertex_offset, meshlet.vertex_count,
                                     meshletTriangles.data() + meshlet.triangle_offset, meshlet.triangle_count,
                                     options.optimizeLevel);
        const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
            meshletVertices.data() + meshlet.vertex_offset, meshletTriangles.data() + meshlet.triangle_offset,
            meshlet.triangle_count, positions, localVertices.size(), sizeof(MeshPackageVertex));

        MeshletRecord record{};
        record.vertexOffset = static_cast<std::uint32_t>(package.meshletVertexIndices.size());
        record.triangleOffset = static_cast<std::uint32_t>(package.meshletTriangles.size());
        record.vertexCount = meshlet.vertex_count;
        record.triangleCount = meshlet.triangle_count;
        record.meshIndex = static_cast<std::uint32_t>(meshIndex);
        record.materialIndex = materialIndex;
        record.flags = flags;
        for (int i = 0; i < 3; ++i)
        {
            record.bounds.center[i] = bounds.center[i];
            record.bounds.coneApex[i] = bounds.cone_apex[i];
            record.bounds.coneAxis[i] = bounds.cone_axis[i];
        }
        record.bounds.radius = bounds.radius;
        record.bounds.coneCutoff = bounds.cone_cutoff;

        package.meshletVertexIndices.reserve(package.meshletVertexIndices.size() + meshlet.vertex_count);
        for (std::uint32_t v = 0; v < meshlet.vertex_count; ++v)
        {
            const std::uint32_t local = meshletVertices[meshlet.vertex_offset + v];
            package.meshletVertexIndices.push_back(globalVertexOffset + local);
        }
        const std::size_t triangleByteCount = static_cast<std::size_t>(meshlet.triangle_count) * 3;
        package.meshletTriangles.insert(package.meshletTriangles.end(),
                                        meshletTriangles.begin() + meshlet.triangle_offset,
                                        meshletTriangles.begin() + meshlet.triangle_offset + triangleByteCount);
        package.meshlets.push_back(record);
        emittedTriangles += meshlet.triangle_count;
    }
    if (emittedTriangles != localIndices.size() / 3)
    {
        throw std::runtime_error(context + " meshlet partition did not cover every source triangle exactly once");
    }
    (void)meshletStart;
}

void AddPrimitive(const std::filesystem::path &source, const tg3_model &model, std::size_t gltfMeshIndex,
                  std::size_t primitiveIndex, const MeshletBuildOptions &options, MeshPackage &package)
{
    const tg3_primitive &primitive = model.meshes[gltfMeshIndex].primitives[primitiveIndex];
    const std::string context = Context(gltfMeshIndex, primitiveIndex);
    if (primitive.targets_count != 0)
    {
        ThrowCompile(source, context + " uses morph targets, which the mesh package does not support");
    }
    if (primitive.mode != -1 && primitive.mode != TG3_MODE_TRIANGLES)
    {
        ThrowCompile(source, context + " is not a triangle-list primitive");
    }
    const int positionAccessor = Muyo::Detail::FindTg3Attribute(primitive, "POSITION");
    if (positionAccessor < 0)
    {
        ThrowCompile(source, context + " has no POSITION attribute");
    }
    const int normalAccessor = Muyo::Detail::FindTg3Attribute(primitive, "NORMAL");
    if (normalAccessor < 0)
    {
        ThrowCompile(source, context + " has no NORMAL attribute");
    }

    std::vector<std::array<float, 4>> positions;
    std::vector<std::array<float, 4>> normals;
    std::vector<std::array<float, 4>> tangents;
    std::vector<std::array<float, 4>> colors;
    std::vector<std::array<float, 4>> uv0;
    std::vector<std::array<float, 4>> uv1;
    try
    {
        positions = ReadFloatAccessor(model, positionAccessor, TG3_TYPE_VEC3, 3, context + " POSITION");
        normals = ReadFloatAccessor(model, normalAccessor, TG3_TYPE_VEC3, 3, context + " NORMAL");
        const int tangentAccessor = Muyo::Detail::FindTg3Attribute(primitive, "TANGENT");
        if (tangentAccessor >= 0)
        {
            tangents = ReadFloatAccessor(model, tangentAccessor, TG3_TYPE_VEC4, 4, context + " TANGENT");
        }
        const int colorAccessor = Muyo::Detail::FindTg3Attribute(primitive, "COLOR_0");
        if (colorAccessor >= 0)
        {
            colors = ReadColorAccessor(model, colorAccessor, context + " COLOR_0");
        }
        const int uv0Accessor = Muyo::Detail::FindTg3Attribute(primitive, "TEXCOORD_0");
        if (uv0Accessor >= 0)
        {
            uv0 = ReadFloatAccessor(model, uv0Accessor, TG3_TYPE_VEC2, 2, context + " TEXCOORD_0");
        }
        const int uv1Accessor = Muyo::Detail::FindTg3Attribute(primitive, "TEXCOORD_1");
        if (uv1Accessor >= 0)
        {
            uv1 = ReadFloatAccessor(model, uv1Accessor, TG3_TYPE_VEC2, 2, context + " TEXCOORD_1");
        }
    }
    catch (const std::exception &error)
    {
        ThrowCompile(source, context + ": " + error.what());
    }

    const std::size_t vertexCount = positions.size();
    if (vertexCount == 0)
    {
        return;
    }
    auto requireCount = [&](const std::vector<std::array<float, 4>> &attribute, const char *name)
    {
        if (!attribute.empty() && attribute.size() != vertexCount)
        {
            ThrowCompile(source, context + " " + name + " count does not match POSITION count");
        }
    };
    requireCount(normals, "NORMAL");
    requireCount(tangents, "TANGENT");
    requireCount(colors, "COLOR_0");
    requireCount(uv0, "TEXCOORD_0");
    requireCount(uv1, "TEXCOORD_1");

    std::vector<std::uint32_t> localIndices;
    if (primitive.indices >= 0)
    {
        try
        {
            localIndices = ReadIndexAccessor(model, primitive.indices, context + " indices");
        }
        catch (const std::exception &error)
        {
            ThrowCompile(source, context + ": " + error.what());
        }
    }
    else
    {
        localIndices.resize(vertexCount);
        for (std::size_t i = 0; i < vertexCount; ++i) localIndices[i] = static_cast<std::uint32_t>(i);
    }
    if (localIndices.empty()) return;
    if ((localIndices.size() % 3) != 0)
    {
        ThrowCompile(source, context + " index count is not a multiple of three");
    }
    for (std::size_t i = 0; i < localIndices.size(); ++i)
    {
        if (localIndices[i] >= vertexCount)
        {
            ThrowCompile(source,
                         context + " index " + std::to_string(i) + " references a vertex outside the primitive");
        }
    }

    std::vector<MeshPackageVertex> localVertices(vertexCount);
    MeshPackageAabb bounds{};
    for (int axis = 0; axis < 3; ++axis)
    {
        bounds.min[axis] = std::numeric_limits<float>::max();
        bounds.max[axis] = std::numeric_limits<float>::lowest();
    }
    for (std::size_t i = 0; i < vertexCount; ++i)
    {
        MeshPackageVertex &vertex = localVertices[i];
        for (int axis = 0; axis < 3; ++axis)
        {
            const float value = positions[i][axis];
            if (!std::isfinite(value)) ThrowCompile(source, context + " POSITION is not finite");
            vertex.position[axis] = value;
            vertex.normal[axis] = normals[i][axis];
            bounds.min[axis] = std::min(bounds.min[axis], value);
            bounds.max[axis] = std::max(bounds.max[axis], value);
        }
        for (int component = 0; component < 4; ++component)
        {
            vertex.tangent[component] = tangents.empty() ? 0.0F : tangents[i][component];
            vertex.color[component] = colors.empty() ? 1.0F : colors[i][component];
        }
        vertex.uv0[0] = uv0.empty() ? 0.0F : uv0[i][0];
        vertex.uv0[1] = uv0.empty() ? 0.0F : uv0[i][1];
        vertex.uv1[0] = uv1.empty() ? 0.0F : uv1[i][0];
        vertex.uv1[1] = uv1.empty() ? 0.0F : uv1[i][1];
    }

    const std::uint32_t materialIndex =
        primitive.material < 0 ? kInvalidMaterialIndex : static_cast<std::uint32_t>(primitive.material);
    const std::uint32_t flags = MaterialFlags(model, primitive.material, context);
    if (package.vertices.size() > std::numeric_limits<std::uint32_t>::max())
    {
        ThrowCompile(source, context + " would overflow the 32-bit global vertex offset");
    }
    const std::uint32_t globalVertexOffset = static_cast<std::uint32_t>(package.vertices.size());
    const std::uint32_t meshIndex = static_cast<std::uint32_t>(package.meshes.size());
    const std::uint32_t firstIndex = static_cast<std::uint32_t>(package.indices.size());
    const std::uint32_t meshletOffset = static_cast<std::uint32_t>(package.meshlets.size());
    package.vertices.insert(package.vertices.end(), localVertices.begin(), localVertices.end());
    for (std::uint32_t index : localIndices)
    {
        package.indices.push_back(globalVertexOffset + index);
    }
    AppendTrianglePartition(options, meshIndex, materialIndex, flags, context, localVertices, localIndices,
                            globalVertexOffset, package);

    MeshRecord mesh{};
    mesh.firstIndex = firstIndex;
    mesh.indexCount = static_cast<std::uint32_t>(localIndices.size());
    mesh.vertexOffset = globalVertexOffset;
    mesh.vertexCount = static_cast<std::uint32_t>(vertexCount);
    mesh.meshletOffset = meshletOffset;
    mesh.meshletCount = static_cast<std::uint32_t>(package.meshlets.size()) - meshletOffset;
    mesh.materialIndex = materialIndex;
    mesh.sourceMeshIndex = static_cast<std::uint32_t>(gltfMeshIndex);
    mesh.sourcePrimitiveIndex = static_cast<std::uint32_t>(primitiveIndex);
    mesh.flags = flags;
    mesh.bounds = bounds;
    package.meshes.push_back(mesh);
}

std::uint64_t SourceHash(std::span<const std::uint8_t> fileBytes, const tg3_model &model)
{
    std::uint64_t hash = Detail::HashBytes(Detail::kFnv1aOffset, fileBytes);
    for (std::uint32_t i = 0; i < model.buffers_count; ++i)
    {
        const tg3_buffer &buffer = model.buffers[i];
        if (buffer.data.count != 0 && buffer.data.data != nullptr)
        {
            hash = Detail::HashBytes(hash, buffer.data.data, static_cast<std::size_t>(buffer.data.count));
        }
    }
    return hash;
}
}  // namespace

MeshPackage CompileGltfToMeshPackage(const std::filesystem::path &source, const MeshletBuildOptions &options)
{
    if (!IsSupportedMeshletMaxVertices(options.maxVertices))
    {
        ThrowCompile(source, "maxVertices " + std::to_string(options.maxVertices) + " is outside the supported 3..256");
    }
    if (!IsSupportedMeshletMaxTriangles(options.maxTriangles))
    {
        ThrowCompile(source,
                     "maxTriangles " + std::to_string(options.maxTriangles) + " is outside the supported 1..256");
    }
    if (options.optimizeLevel > 9)
    {
        ThrowCompile(source, "optimizeLevel must be in 0..9");
    }

    const std::vector<std::uint8_t> sourceBytes = ReadSourceBytes(source);
    tinygltf3::Model model;
    tinygltf3::ErrorStack errors;
    tg3_parse_options parseOptions;
    tg3_parse_options_init(&parseOptions);
    parseOptions.images_as_is = 1;
    const std::string baseDir = source.parent_path().string();
    const tg3_error_code parseResult =
        tg3_parse_auto(model.get(), errors.get(), sourceBytes.data(), static_cast<std::uint64_t>(sourceBytes.size()),
                       baseDir.data(), static_cast<std::uint32_t>(baseDir.size()), &parseOptions);
    if (parseResult != TG3_OK)
    {
        ThrowCompile(source, "glTF load failed: " + Muyo::Detail::FormatTg3Errors(*errors.get(), parseResult));
    }
    const tg3_model &gltfModel = *model.get();

    MeshPackage package;
    package.header.meshletMaxVertices = options.maxVertices;
    package.header.meshletMaxTriangles = options.maxTriangles;
    package.header.flags = 0;
    package.header.builderFlags =
        (options.mode == MeshletBuildMode::Spatial ? kMeshPackageBuilderModeSpatial : kMeshPackageBuilderModeFlexible) |
        (options.optimizeLevel << kMeshPackageBuilderOptimizeShift);
    package.header.materialCount = gltfModel.materials_count;
    package.header.sourceHash = SourceHash(sourceBytes, gltfModel);

    for (std::size_t meshIndex = 0; meshIndex < gltfModel.meshes_count; ++meshIndex)
    {
        for (std::size_t primitiveIndex = 0; primitiveIndex < gltfModel.meshes[meshIndex].primitives_count;
             ++primitiveIndex)
        {
            AddPrimitive(source, gltfModel, meshIndex, primitiveIndex, options, package);
        }
    }
    if (package.meshes.empty())
    {
        ThrowCompile(source, "has no non-empty triangle primitives");
    }
    return package;
}
}  // namespace Muyo::Assets
