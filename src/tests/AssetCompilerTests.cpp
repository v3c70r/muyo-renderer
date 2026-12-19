// Offline meshlet compiler and mesh package tests. No device or Vulkan object is created.

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "MeshPackage.h"
#include "MeshletCompiler.h"

namespace
{
using Catch::Matchers::ContainsSubstring;
using Muyo::Assets::HasMeshFlag;
using Muyo::Assets::MeshFlag;
using Muyo::Assets::MeshletBuildMode;
using Muyo::Assets::MeshletBuildOptions;
using Muyo::Assets::MeshPackage;

std::filesystem::path TempDirectory(const std::string& name)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / ("muyo_asset_compiler_tests_" + name);
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    return directory;
}

void WriteFile(const std::filesystem::path& path, const void* data, std::size_t size)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    REQUIRE(out.good());
}

void WriteText(const std::filesystem::path& path, const std::string& text)
{
    WriteFile(path, text.data(), text.size());
}

std::string Base64(const std::vector<std::uint8_t>& bytes)
{
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3)
    {
        const std::uint32_t a = bytes[i];
        const std::uint32_t b = i + 1 < bytes.size() ? bytes[i + 1] : 0;
        const std::uint32_t c = i + 2 < bytes.size() ? bytes[i + 2] : 0;
        const std::uint32_t value = (a << 16) | (b << 8) | c;
        result.push_back(kTable[(value >> 18) & 63]);
        result.push_back(kTable[(value >> 12) & 63]);
        result.push_back(i + 1 < bytes.size() ? kTable[(value >> 6) & 63] : '=');
        result.push_back(i + 2 < bytes.size() ? kTable[value & 63] : '=');
    }
    return result;
}

struct TriangleSoup
{
    std::vector<std::uint8_t> buffer;
    std::uint32_t triangles = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t positionBytes = 0;
    std::uint32_t normalBytes = 0;
    std::uint32_t indexBytes = 0;
    float min[3] = {0.0F, 0.0F, 0.0F};
    float max[3] = {0.0F, 0.0F, 0.0F};
};

TriangleSoup MakeTriangleSoup(std::uint32_t triangles)
{
    TriangleSoup soup;
    soup.triangles = triangles;
    soup.vertexCount = triangles * 3;
    std::vector<float> positions;
    std::vector<float> normals;
    positions.reserve(static_cast<std::size_t>(soup.vertexCount) * 3);
    for (std::uint32_t i = 0; i < triangles; ++i)
    {
        const float x = static_cast<float>(i) * 2.0F;
        positions.insert(positions.end(), {x, 0.0F, 0.0F, x + 1.0F, 0.0F, 0.0F, x, 1.0F, 0.0F});
        normals.insert(normals.end(), {0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F});
    }
    soup.positionBytes = static_cast<std::uint32_t>(positions.size() * sizeof(float));
    soup.normalBytes = static_cast<std::uint32_t>(normals.size() * sizeof(float));
    soup.max[0] = static_cast<float>(triangles - 1) * 2.0F + 1.0F;
    soup.max[1] = 1.0F;

    auto append = [&](const auto& values)
    {
        const std::size_t offset = soup.buffer.size();
        soup.buffer.resize(offset + values.size() * sizeof(values[0]));
        std::memcpy(soup.buffer.data() + offset, values.data(), values.size() * sizeof(values[0]));
    };
    append(positions);
    append(normals);
    std::vector<std::uint32_t> indices(soup.vertexCount);
    for (std::uint32_t i = 0; i < soup.vertexCount; ++i) indices[i] = i;
    soup.indexBytes = static_cast<std::uint32_t>(indices.size() * sizeof(std::uint32_t));
    append(indices);
    return soup;
}

std::string BuildSoupGltf(const TriangleSoup& soup, const std::string& bufferUri)
{
    const std::uint32_t indexOffset = soup.positionBytes + soup.normalBytes;
    std::ostringstream json;
    json << "{\n"
         << "  \"asset\": {\"version\": \"2.0\"},\n"
         << "  \"scene\": 0,\n"
         << "  \"scenes\": [{\"nodes\": [0]}],\n"
         << "  \"nodes\": [{\"mesh\": 0}],\n"
         << "  \"meshes\": [{\"name\": \"soup\", \"primitives\": [\n"
         << "    {\"attributes\": {\"POSITION\": 0, \"NORMAL\": 1}, \"indices\": 2, \"material\": 0},\n"
         << "    {\"attributes\": {\"POSITION\": 0, \"NORMAL\": 1}, \"indices\": 3, \"material\": 1}\n"
         << "  ]}],\n"
         << "  \"materials\": [\n"
         << "    {\"name\": \"FoliageMask\", \"alphaMode\": \"MASK\", \"alphaCutoff\": 0.4, \"doubleSided\": true},\n"
         << "    {\"name\": \"GlassBlend\", \"alphaMode\": \"BLEND\"}\n"
         << "  ],\n"
         << "  \"buffers\": [{\"byteLength\": " << soup.buffer.size();
    if (!bufferUri.empty()) json << ", \"uri\": \"" << bufferUri << "\"";
    json << "}],\n"
         << "  \"bufferViews\": [\n"
         << "    {\"buffer\": 0, \"byteOffset\": 0, \"byteLength\": " << soup.positionBytes << "},\n"
         << "    {\"buffer\": 0, \"byteOffset\": " << soup.positionBytes << ", \"byteLength\": " << soup.normalBytes
         << "},\n"
         << "    {\"buffer\": 0, \"byteOffset\": " << indexOffset << ", \"byteLength\": " << soup.indexBytes << "}\n"
         << "  ],\n"
         << "  \"accessors\": [\n"
         << "    {\"bufferView\": 0, \"componentType\": 5126, \"count\": " << soup.vertexCount
         << ", \"type\": \"VEC3\", \"min\": [0, 0, 0], \"max\": [" << soup.max[0] << ", " << soup.max[1] << ", 0]},\n"
         << "    {\"bufferView\": 1, \"componentType\": 5126, \"count\": " << soup.vertexCount
         << ", \"type\": \"VEC3\"},\n"
         << "    {\"bufferView\": 2, \"componentType\": 5125, \"count\": " << soup.vertexCount
         << ", \"type\": \"SCALAR\"},\n"
         << "    {\"bufferView\": 2, \"componentType\": 5125, \"count\": 3, \"type\": \"SCALAR\"}\n"
         << "  ]\n"
         << "}\n";
    return json.str();
}

void WriteGlb(const std::filesystem::path& path, const std::string& json, const std::vector<std::uint8_t>& binary)
{
    auto align4 = [](std::size_t value) { return (value + 3) & ~std::size_t{3}; };
    const std::size_t jsonSize = align4(json.size());
    const std::size_t binSize = align4(binary.size());
    const std::size_t total = 12 + 8 + jsonSize + 8 + binSize;
    std::vector<std::uint8_t> file(total, 0);
    auto put32 = [&](std::size_t offset, std::uint32_t value)
    { std::memcpy(file.data() + offset, &value, sizeof(value)); };
    put32(0, 0x46546C67);  // "glTF"
    put32(4, 2);
    put32(8, static_cast<std::uint32_t>(total));
    put32(12, static_cast<std::uint32_t>(jsonSize));
    put32(16, 0x4E4F534A);  // "JSON"
    std::memcpy(file.data() + 20, json.data(), json.size());
    std::fill(file.begin() + 20 + json.size(), file.begin() + 20 + jsonSize, std::uint8_t{' '});
    const std::size_t binOffset = 20 + jsonSize;
    put32(binOffset, static_cast<std::uint32_t>(binSize));
    put32(binOffset + 4, 0x004E4942);  // "BIN\0"
    std::memcpy(file.data() + binOffset + 8, binary.data(), binary.size());
    WriteFile(path, file.data(), file.size());
}

std::string InspectPackage(const MeshPackage& package)
{
    std::ostringstream out;
    out << "meshes=" << package.meshes.size() << " vertices=" << package.vertices.size()
        << " indices=" << package.indices.size() << " meshlets=" << package.meshlets.size();
    return out.str();
}

void CheckTrianglePartition(const MeshPackage& package)
{
    std::map<std::array<std::uint32_t, 3>, int> expected;
    for (const Muyo::Assets::MeshRecord& mesh : package.meshes)
    {
        for (std::uint32_t i = 0; i < mesh.indexCount; i += 3)
        {
            std::array<std::uint32_t, 3> triangle{package.indices[mesh.firstIndex + i],
                                                  package.indices[mesh.firstIndex + i + 1],
                                                  package.indices[mesh.firstIndex + i + 2]};
            std::sort(triangle.begin(), triangle.end());
            ++expected[triangle];
        }
    }
    std::map<std::array<std::uint32_t, 3>, int> actual;
    for (const Muyo::Assets::MeshletRecord& meshlet : package.meshlets)
    {
        for (std::uint32_t t = 0; t < meshlet.triangleCount; ++t)
        {
            std::array<std::uint32_t, 3> triangle{};
            for (std::uint32_t c = 0; c < 3; ++c)
            {
                const std::uint32_t local = package.meshletTriangles[meshlet.triangleOffset + t * 3 + c];
                triangle[c] = package.meshletVertexIndices[meshlet.vertexOffset + local];
            }
            std::sort(triangle.begin(), triangle.end());
            ++actual[triangle];
        }
    }
    CHECK(actual == expected);
}

void CheckBoundsContainVertices(const MeshPackage& package)
{
    for (const Muyo::Assets::MeshletRecord& meshlet : package.meshlets)
    {
        for (std::uint32_t v = 0; v < meshlet.vertexCount; ++v)
        {
            const auto& vertex = package.vertices[package.meshletVertexIndices[meshlet.vertexOffset + v]];
            const float dx = vertex.position[0] - meshlet.bounds.center[0];
            const float dy = vertex.position[1] - meshlet.bounds.center[1];
            const float dz = vertex.position[2] - meshlet.bounds.center[2];
            CHECK(std::sqrt(dx * dx + dy * dy + dz * dz) <= meshlet.bounds.radius + 1e-4F);
        }
        // The fixtures are flat triangle soups whose winding faces +Z. Meshoptimizer's normal cone
        // must therefore be unit-length and point at +Z; its cutoff is a cosine.
        const float cx = meshlet.bounds.coneAxis[0];
        const float cy = meshlet.bounds.coneAxis[1];
        const float cz = meshlet.bounds.coneAxis[2];
        CHECK(std::sqrt(cx * cx + cy * cy + cz * cz) == Catch::Approx(1.0F).margin(1e-3F));
        CHECK(cz > 0.99F);
        CHECK(meshlet.bounds.coneCutoff >= -1.0F);
        CHECK(meshlet.bounds.coneCutoff <= 1.0F);
    }
    for (const Muyo::Assets::MeshRecord& mesh : package.meshes)
    {
        for (std::uint32_t v = 0; v < mesh.vertexCount; ++v)
        {
            const auto& vertex = package.vertices[mesh.vertexOffset + v];
            for (int axis = 0; axis < 3; ++axis)
            {
                CHECK(vertex.position[axis] >= mesh.bounds.min[axis] - 1e-5F);
                CHECK(vertex.position[axis] <= mesh.bounds.max[axis] + 1e-5F);
            }
        }
    }
}

std::string ParseError(const std::vector<std::uint8_t>& bytes)
{
    try
    {
        (void)Muyo::Assets::ParseMeshPackage(bytes);
    }
    catch (const std::runtime_error& error)
    {
        return error.what();
    }
    return {};
}
}  // namespace

TEST_CASE("AssetCompiler: triangle soup compiles deterministically and round-trips", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("roundtrip");
    const TriangleSoup soup = MakeTriangleSoup(180);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));

    const MeshletBuildOptions options{};
    const MeshPackage first = Muyo::Assets::CompileGltfToMeshPackage(scene, options);
    const MeshPackage second = Muyo::Assets::CompileGltfToMeshPackage(scene, options);
    const std::vector<std::uint8_t> firstBytes = Muyo::Assets::SerializeMeshPackage(first);
    const std::vector<std::uint8_t> secondBytes = Muyo::Assets::SerializeMeshPackage(second);
    INFO(InspectPackage(first));
    CHECK(first.meshes.size() == 2);
    CHECK(first.vertices.size() == 2 * soup.vertexCount);
    CHECK(first.indices.size() == soup.vertexCount + 3);
    CHECK(first.meshes[0].indexCount == soup.vertexCount);
    CHECK(first.meshes[1].indexCount == 3);
    CHECK(first.header.sourceHash != 0);
    CHECK(firstBytes == secondBytes);
    CHECK(Muyo::Assets::SerializeMeshPackage(first) == firstBytes);

    const std::filesystem::path packagePath = directory / "soup.muyomesh";
    Muyo::Assets::SaveMeshPackage(first, packagePath);
    const MeshPackage loaded = Muyo::Assets::LoadMeshPackage(packagePath);
    CHECK(loaded.header.formatVersion == Muyo::Assets::kMeshPackageFormatVersion);
    CHECK(loaded.header.vertexCount == first.vertices.size());
    CHECK(loaded.header.indexCount == first.indices.size());
    CHECK(loaded.header.triangleCount == first.indices.size() / 3);
    CHECK(loaded.header.meshCount == first.meshes.size());
    CHECK(loaded.header.meshletCount == first.meshlets.size());
    CHECK(loaded.header.meshletMaxVertices == options.maxVertices);
    CHECK(loaded.header.meshletMaxTriangles == options.maxTriangles);
    CHECK(loaded.header.builderFlags == ((options.optimizeLevel << Muyo::Assets::kMeshPackageBuilderOptimizeShift) |
                                         Muyo::Assets::kMeshPackageBuilderModeFlexible));
    CHECK(loaded.vertices.size() == first.vertices.size());
    CHECK(std::memcmp(loaded.vertices.data(), first.vertices.data(),
                      loaded.vertices.size() * sizeof(loaded.vertices[0])) == 0);
    CHECK(loaded.indices == first.indices);
    CHECK(loaded.meshletVertexIndices == first.meshletVertexIndices);
    CHECK(loaded.meshletTriangles == first.meshletTriangles);
    CHECK(loaded.meshes.size() == first.meshes.size());
    CHECK(loaded.meshlets.size() == first.meshlets.size());
}

TEST_CASE("AssetCompiler: every triangle lands in exactly one meshlet, with containing bounds", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("partition");
    const TriangleSoup soup = MakeTriangleSoup(180);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));
    const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(scene);
    INFO(InspectPackage(package));
    CHECK(package.meshes.size() == 2);
    CHECK(package.meshlets.size() > 2);
    CHECK(package.header.materialCount == 2);
    for (const auto& meshlet : package.meshlets)
    {
        CHECK(meshlet.vertexCount <= package.header.meshletMaxVertices);
        CHECK(meshlet.triangleCount <= package.header.meshletMaxTriangles);
    }
    CheckTrianglePartition(package);
    CheckBoundsContainVertices(package);
}

TEST_CASE("AssetCompiler: alpha and double-sided flags survive per mesh and per meshlet", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("flags");
    const TriangleSoup soup = MakeTriangleSoup(8);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));
    const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(scene);
    REQUIRE(package.meshes.size() == 2);
    CHECK(package.meshes[0].materialIndex == 0);
    CHECK(HasMeshFlag(package.meshes[0].flags, MeshFlag::AlphaMask));
    CHECK(HasMeshFlag(package.meshes[0].flags, MeshFlag::DoubleSided));
    CHECK_FALSE(HasMeshFlag(package.meshes[0].flags, MeshFlag::AlphaBlend));
    CHECK(package.meshes[1].materialIndex == 1);
    CHECK(HasMeshFlag(package.meshes[1].flags, MeshFlag::AlphaBlend));
    CHECK_FALSE(HasMeshFlag(package.meshes[1].flags, MeshFlag::AlphaMask));
    for (const auto& meshlet : package.meshlets)
    {
        const auto& owner = package.meshes[meshlet.meshIndex];
        CHECK(meshlet.materialIndex == owner.materialIndex);
        CHECK(meshlet.flags == owner.flags);
    }
}

TEST_CASE("AssetCompiler: the profile bounds every meshlet", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("profiles");
    const TriangleSoup soup = MakeTriangleSoup(180);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));

    const std::array<MeshletBuildOptions, 4> profiles{{
        {.maxVertices = 32, .maxTriangles = 32},
        {.maxVertices = 64, .maxTriangles = 64},
        {.maxVertices = 64, .maxTriangles = 126},
        {.maxVertices = 128, .maxTriangles = 256},
    }};
    for (const MeshletBuildOptions& options : profiles)
    {
        const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(scene, options);
        const MeshPackage loaded = Muyo::Assets::ParseMeshPackage(Muyo::Assets::SerializeMeshPackage(package));
        INFO(InspectPackage(loaded));
        CHECK(loaded.header.meshletMaxVertices == options.maxVertices);
        CHECK(loaded.header.meshletMaxTriangles == options.maxTriangles);
        CHECK(loaded.header.builderFlags == ((options.optimizeLevel << Muyo::Assets::kMeshPackageBuilderOptimizeShift) |
                                             Muyo::Assets::kMeshPackageBuilderModeFlexible));
        for (const auto& meshlet : loaded.meshlets)
        {
            CHECK(meshlet.vertexCount <= options.maxVertices);
            CHECK(meshlet.triangleCount <= options.maxTriangles);
        }
        CheckTrianglePartition(loaded);
        CheckBoundsContainVertices(loaded);
    }
}

TEST_CASE("AssetCompiler: spatial mode is recorded in the header", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("spatial");
    const TriangleSoup soup = MakeTriangleSoup(60);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));
    MeshletBuildOptions options;
    options.mode = MeshletBuildMode::Spatial;
    const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(scene, options);
    const MeshPackage loaded = Muyo::Assets::ParseMeshPackage(Muyo::Assets::SerializeMeshPackage(package));
    CHECK((loaded.header.builderFlags & Muyo::Assets::kMeshPackageBuilderModeMask) ==
          Muyo::Assets::kMeshPackageBuilderModeSpatial);
    CHECK(((loaded.header.builderFlags >> Muyo::Assets::kMeshPackageBuilderOptimizeShift) &
           Muyo::Assets::kMeshPackageBuilderOptimizeMask) == options.optimizeLevel);
    CheckTrianglePartition(loaded);
    CheckBoundsContainVertices(loaded);
}

TEST_CASE("AssetCompiler: interleaved data, tangents and normalized colors read correctly", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("interleaved");
    const float positions[4][3] = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}};
    const float uvs[4][2] = {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}};
    std::vector<std::uint8_t> buffer;
    auto appendFloat = [&](float value)
    {
        std::uint8_t bytes[sizeof(float)];
        std::memcpy(bytes, &value, sizeof(value));
        buffer.insert(buffer.end(), bytes, bytes + sizeof(bytes));
    };
    for (int v = 0; v < 4; ++v)
    {
        for (float value : positions[v]) appendFloat(value);
        for (int i = 0; i < 3; ++i) appendFloat(i == 2 ? 1.0F : 0.0F);
        appendFloat(1.0F);
        appendFloat(0.0F);
        appendFloat(0.0F);
        appendFloat(1.0F);
        buffer.insert(buffer.end(), {255, 128, 64, 255});
        appendFloat(uvs[v][0]);
        appendFloat(uvs[v][1]);
    }
    const std::uint16_t indices[6] = {0, 1, 2, 2, 3, 0};
    const std::size_t indexOffset = buffer.size();
    for (std::uint16_t index : indices)
    {
        std::uint8_t bytes[sizeof(index)];
        std::memcpy(bytes, &index, sizeof(index));
        buffer.insert(buffer.end(), bytes, bytes + sizeof(bytes));
    }
    const std::string uri = "data:application/octet-stream;base64," + Base64(buffer);
    std::ostringstream json;
    json << "{\n"
         << "  \"asset\": {\"version\": \"2.0\"},\n"
         << "  \"scene\": 0, \"scenes\": [{\"nodes\": [0]}], \"nodes\": [{\"mesh\": 0}],\n"
         << "  \"meshes\": [{\"primitives\": [{\"attributes\": {\"POSITION\": 0, \"NORMAL\": 1, \"TANGENT\": 2, "
            "\"COLOR_0\": 3, \"TEXCOORD_0\": 4}, \"indices\": 5, \"material\": 0}]}],\n"
         << "  \"materials\": [{\"name\": \"leaf\", \"alphaMode\": \"MASK\", \"doubleSided\": true}],\n"
         << "  \"buffers\": [{\"byteLength\": " << buffer.size() << ", \"uri\": \"" << uri << "\"}],\n"
         << "  \"bufferViews\": [\n"
         << "    {\"buffer\": 0, \"byteOffset\": 0, \"byteLength\": " << indexOffset << ", \"byteStride\": 52},\n"
         << "    {\"buffer\": 0, \"byteOffset\": " << indexOffset << ", \"byteLength\": " << buffer.size() - indexOffset
         << "}\n"
         << "  ],\n"
         << "  \"accessors\": [\n"
         << "    {\"bufferView\": 0, \"byteOffset\": 0, \"componentType\": 5126, \"count\": 4, \"type\": \"VEC3\", "
            "\"min\": [0, 0, 0], \"max\": [1, 1, 0]},\n"
         << "    {\"bufferView\": 0, \"byteOffset\": 12, \"componentType\": 5126, \"count\": 4, \"type\": \"VEC3\"},\n"
         << "    {\"bufferView\": 0, \"byteOffset\": 24, \"componentType\": 5126, \"count\": 4, \"type\": \"VEC4\"},\n"
         << "    {\"bufferView\": 0, \"byteOffset\": 40, \"componentType\": 5121, \"count\": 4, \"type\": \"VEC4\", "
            "\"normalized\": true},\n"
         << "    {\"bufferView\": 0, \"byteOffset\": 44, \"componentType\": 5126, \"count\": 4, \"type\": \"VEC2\"},\n"
         << "    {\"bufferView\": 1, \"componentType\": 5123, \"count\": 6, \"type\": \"SCALAR\"}\n"
         << "  ]\n"
         << "}\n";
    const std::filesystem::path scene = directory / "interleaved.gltf";
    WriteText(scene, json.str());

    const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(scene);
    REQUIRE(package.vertices.size() == 4);
    CHECK(package.vertices[1].position[0] == Catch::Approx(1.0F));
    CHECK(package.vertices[1].position[1] == Catch::Approx(0.0F));
    CHECK(package.vertices[0].normal[2] == Catch::Approx(1.0F));
    CHECK(package.vertices[0].tangent[0] == Catch::Approx(1.0F));
    CHECK(package.vertices[0].tangent[3] == Catch::Approx(1.0F));
    CHECK(package.vertices[0].color[0] == Catch::Approx(1.0F));
    CHECK(package.vertices[0].color[1] == Catch::Approx(128.0F / 255.0F));
    CHECK(package.vertices[0].color[2] == Catch::Approx(64.0F / 255.0F));
    CHECK(package.vertices[3].uv0[0] == Catch::Approx(0.0F));
    CHECK(package.vertices[3].uv0[1] == Catch::Approx(1.0F));
    CHECK(package.vertices[0].uv1[0] == Catch::Approx(0.0F));
    CHECK(package.indices.size() == 6);
    REQUIRE(package.meshes.size() == 1);
    CHECK(package.meshes[0].materialIndex == 0);
    CHECK(HasMeshFlag(package.meshes[0].flags, MeshFlag::AlphaMask));
    CHECK(HasMeshFlag(package.meshes[0].flags, MeshFlag::DoubleSided));
    const MeshPackage loaded = Muyo::Assets::ParseMeshPackage(Muyo::Assets::SerializeMeshPackage(package));
    CHECK(loaded.vertices[0].tangent[3] == Catch::Approx(1.0F));
    CHECK(loaded.vertices[0].color[1] == Catch::Approx(128.0F / 255.0F));
}

TEST_CASE("AssetCompiler: GLB input compiles", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("glb");
    const TriangleSoup soup = MakeTriangleSoup(4);
    const std::filesystem::path gltf = directory / "scene.glb";
    WriteGlb(gltf, BuildSoupGltf(soup, ""), soup.buffer);
    const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(gltf);
    CHECK(package.meshes.size() == 2);
    CHECK(package.vertices.size() == 2 * soup.vertexCount);
    CHECK(package.indices.size() == soup.vertexCount + 3);
    CheckTrianglePartition(package);
}

TEST_CASE("AssetCompiler: an out-of-range profile is rejected", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("bad_profile");
    const TriangleSoup soup = MakeTriangleSoup(2);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));
    CHECK_THROWS_WITH(Muyo::Assets::CompileGltfToMeshPackage(scene, {.maxVertices = 2}),
                      ContainsSubstring("maxVertices"));
    CHECK_THROWS_WITH(Muyo::Assets::CompileGltfToMeshPackage(scene, {.maxTriangles = 257}),
                      ContainsSubstring("maxTriangles"));
}

TEST_CASE("MeshPackage: the loader rejects bad magic, version, checksum and truncation", "[AssetCompiler]")
{
    const std::filesystem::path directory = TempDirectory("reject");
    const TriangleSoup soup = MakeTriangleSoup(12);
    const std::filesystem::path scene = directory / "soup.gltf";
    WriteText(scene, BuildSoupGltf(soup, "data:application/octet-stream;base64," + Base64(soup.buffer)));
    const MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(scene);
    const std::vector<std::uint8_t> bytes = Muyo::Assets::SerializeMeshPackage(package);

    auto badMagic = bytes;
    badMagic[0] ^= 0x5A;
    CHECK_THAT(ParseError(badMagic), ContainsSubstring("bad magic"));

    auto badVersion = bytes;
    const std::size_t versionOffset = offsetof(Muyo::Assets::MeshPackageHeader, formatVersion);
    badVersion[versionOffset] = 99;
    CHECK_THAT(ParseError(badVersion), ContainsSubstring("unsupported format version"));

    auto badHash = bytes;
    badHash.back() ^= 0x5A;
    CHECK_THAT(ParseError(badHash), ContainsSubstring("content hash mismatch"));

    auto truncated = bytes;
    truncated.resize(truncated.size() - 4);
    CHECK_THAT(ParseError(truncated), ContainsSubstring("content hash mismatch"));

    const std::filesystem::path missing = directory / "does-not-exist.muyomesh";
    CHECK_THROWS_WITH(Muyo::Assets::LoadMeshPackage(missing), ContainsSubstring("does-not-exist.muyomesh"));
}
