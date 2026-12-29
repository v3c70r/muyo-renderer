#include "MeshPackage.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "AssetHash.h"

namespace Muyo::Assets
{
namespace
{
static_assert(std::endian::native == std::endian::little,
              "MeshPackage v1 is a little-endian file format built from host-layout structures");

constexpr std::size_t kSectionCount = 6;
constexpr std::uint32_t kKnownMeshFlagMask =
    ToBits(MeshFlag::DoubleSided) | ToBits(MeshFlag::AlphaMask) | ToBits(MeshFlag::AlphaBlend);

static_assert(static_cast<std::uint32_t>(MeshPackageSectionId::MeshletEncoded) == kSectionCount);

/// Round up to an alignment that is always a power of two here.
constexpr std::uint64_t AlignUp(std::uint64_t value, std::uint64_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

[[noreturn]] void Fail(const std::string &message) { throw std::runtime_error(message); }

std::string MeshName(std::size_t index) { return "mesh " + std::to_string(index); }

std::string MeshletName(std::size_t index) { return "meshlet " + std::to_string(index); }

void RequireCountFitsU32(std::uint64_t count, const char *what)
{
    if (count > std::numeric_limits<std::uint32_t>::max())
    {
        Fail(std::string(what) + " (" + std::to_string(count) + ") does not fit the 32-bit package offsets");
    }
}

void ValidatePackageData(const MeshPackage &package)
{
    const MeshPackageHeader &header = package.header;
    if (!IsSupportedMeshletMaxVertices(header.meshletMaxVertices))
    {
        Fail("meshletMaxVertices " + std::to_string(header.meshletMaxVertices) + " is outside the supported 3..256");
    }
    if (!IsSupportedMeshletMaxTriangles(header.meshletMaxTriangles))
    {
        Fail("meshletMaxTriangles " + std::to_string(header.meshletMaxTriangles) + " is outside the supported 1..256");
    }
    if (header.flags != 0)
    {
        Fail("v1 header flags must be zero");
    }
    if ((header.builderFlags & ~kMeshPackageBuilderKnownMask) != 0)
    {
        Fail("header builderFlags has unknown bits " + std::to_string(header.builderFlags));
    }
    const std::uint32_t builderMode = header.builderFlags & kMeshPackageBuilderModeMask;
    const std::uint32_t optimizeLevel =
        (header.builderFlags & (kMeshPackageBuilderOptimizeMask << kMeshPackageBuilderOptimizeShift)) >>
        kMeshPackageBuilderOptimizeShift;
    if (builderMode != kMeshPackageBuilderModeFlexible && builderMode != kMeshPackageBuilderModeSpatial)
    {
        Fail("header builderFlags has unsupported meshlet mode " + std::to_string(builderMode));
    }
    if (optimizeLevel > 9)
    {
        Fail("header builderFlags has optimize level " + std::to_string(optimizeLevel) + " outside 0..9");
    }
    if (package.meshes.empty()) Fail("has no meshes");
    if (package.vertices.empty()) Fail("has no vertices");
    if (package.indices.empty()) Fail("has no indices");
    if (package.meshlets.empty()) Fail("has no meshlets");
    if ((package.indices.size() % 3) != 0) Fail("index count is not a multiple of three");
    if ((package.meshletTriangles.size() % 3) != 0) Fail("meshlet triangle bytes are not a multiple of three");

    RequireCountFitsU32(package.vertices.size(), "vertex count");
    RequireCountFitsU32(package.indices.size(), "index count");
    RequireCountFitsU32(package.meshletVertexIndices.size(), "meshlet vertex count");
    RequireCountFitsU32(package.meshletTriangles.size() / 3, "meshlet triangle count");

    const std::uint64_t vertexCount = package.vertices.size();
    const std::uint64_t indexCount = package.indices.size();
    const std::uint64_t meshletCount = package.meshlets.size();

    std::uint64_t totalMeshletTriangles = 0;
    for (std::size_t i = 0; i < package.meshes.size(); ++i)
    {
        const MeshRecord &mesh = package.meshes[i];
        const std::string name = MeshName(i);
        if (mesh.indexCount == 0) Fail(name + " has no indices");
        if (mesh.vertexCount == 0) Fail(name + " has no vertices");
        if (mesh.meshletCount == 0) Fail(name + " has no meshlets");
        if ((mesh.indexCount % 3) != 0) Fail(name + " has an index count that is not a multiple of three");
        if (static_cast<std::uint64_t>(mesh.firstIndex) + mesh.indexCount > indexCount)
        {
            Fail(name + " index range is outside the index buffer");
        }
        if (static_cast<std::uint64_t>(mesh.vertexOffset) + mesh.vertexCount > vertexCount)
        {
            Fail(name + " vertex range is outside the vertex buffer");
        }
        if (static_cast<std::uint64_t>(mesh.meshletOffset) + mesh.meshletCount > meshletCount)
        {
            Fail(name + " meshlet range is outside the meshlet buffer");
        }
        if (mesh.materialIndex != kInvalidMaterialIndex && mesh.materialIndex >= header.materialCount)
        {
            Fail(name + " material index " + std::to_string(mesh.materialIndex) + " is not below materialCount " +
                 std::to_string(header.materialCount));
        }
        if ((mesh.flags & ~kKnownMeshFlagMask) != 0)
        {
            Fail(name + " has unknown flag bits " + std::to_string(mesh.flags & ~kKnownMeshFlagMask));
        }
        for (std::uint32_t j = 0; j < mesh.indexCount; ++j)
        {
            if (package.indices[mesh.firstIndex + j] >= package.vertices.size())
            {
                Fail(name + " index " + std::to_string(j) + " references a vertex outside the vertex buffer");
            }
        }
        bool finite = true;
        for (float value : mesh.bounds.min) finite = finite && std::isfinite(value);
        for (float value : mesh.bounds.max) finite = finite && std::isfinite(value);
        if (!finite) Fail(name + " bounds are not finite");
        for (int axis = 0; axis < 3; ++axis)
        {
            if (mesh.bounds.min[axis] > mesh.bounds.max[axis]) Fail(name + " bounds have min greater than max");
        }
    }

    for (std::size_t i = 0; i < package.meshlets.size(); ++i)
    {
        const MeshletRecord &meshlet = package.meshlets[i];
        const std::string name = MeshletName(i);
        if (meshlet.vertexCount == 0) Fail(name + " has no vertices");
        if (meshlet.triangleCount == 0) Fail(name + " has no triangles");
        if (meshlet.vertexCount > header.meshletMaxVertices)
        {
            Fail(name + " vertex count " + std::to_string(meshlet.vertexCount) + " exceeds the profile maximum " +
                 std::to_string(header.meshletMaxVertices));
        }
        if (meshlet.triangleCount > header.meshletMaxTriangles)
        {
            Fail(name + " triangle count " + std::to_string(meshlet.triangleCount) + " exceeds the profile maximum " +
                 std::to_string(header.meshletMaxTriangles));
        }
        if (static_cast<std::uint64_t>(meshlet.vertexOffset) + meshlet.vertexCount >
            package.meshletVertexIndices.size())
        {
            Fail(name + " vertex range is outside the meshlet vertex array");
        }
        if (static_cast<std::uint64_t>(meshlet.triangleOffset) + static_cast<std::uint64_t>(meshlet.triangleCount) * 3 >
            package.meshletTriangles.size())
        {
            Fail(name + " triangle range is outside the meshlet triangle array");
        }
        if (meshlet.meshIndex >= package.meshes.size()) Fail(name + " mesh index is out of range");
        const MeshRecord &owner = package.meshes[meshlet.meshIndex];
        if (meshlet.materialIndex != owner.materialIndex || meshlet.flags != owner.flags)
        {
            Fail(name + " material/flags disagree with its owning mesh");
        }
        if (meshlet.materialIndex != kInvalidMaterialIndex && meshlet.materialIndex >= header.materialCount)
        {
            Fail(name + " material index is not below materialCount");
        }
        if ((meshlet.flags & ~kKnownMeshFlagMask) != 0) Fail(name + " has unknown flag bits");
        for (std::uint32_t j = 0; j < meshlet.vertexCount; ++j)
        {
            if (package.meshletVertexIndices[meshlet.vertexOffset + j] >= package.vertices.size())
            {
                Fail(name + " meshlet vertex " + std::to_string(j) + " references a vertex outside the vertex buffer");
            }
        }
        for (std::uint32_t t = 0; t < meshlet.triangleCount; ++t)
        {
            const std::size_t triangleOffset = meshlet.triangleOffset + static_cast<std::size_t>(t) * 3;
            for (std::size_t c = 0; c < 3; ++c)
            {
                if (package.meshletTriangles[triangleOffset + c] >= meshlet.vertexCount)
                {
                    Fail(name + " triangle " + std::to_string(t) + " references a local vertex outside the meshlet");
                }
            }
        }
        bool finite = true;
        for (float value : meshlet.bounds.center) finite = finite && std::isfinite(value);
        finite = finite && std::isfinite(meshlet.bounds.radius) && meshlet.bounds.radius >= 0.0F;
        for (float value : meshlet.bounds.coneApex) finite = finite && std::isfinite(value);
        for (float value : meshlet.bounds.coneAxis) finite = finite && std::isfinite(value);
        finite = finite && std::isfinite(meshlet.bounds.coneCutoff);
        if (!finite) Fail(name + " bounds are not finite");
        totalMeshletTriangles += meshlet.triangleCount;
    }

    if (totalMeshletTriangles * 3 != package.meshletTriangles.size())
    {
        Fail("meshlet triangle array size does not match the sum of the meshlet triangle counts");
    }
    std::uint64_t totalMeshletVertices = 0;
    for (const MeshletRecord &meshlet : package.meshlets) totalMeshletVertices += meshlet.vertexCount;
    if (totalMeshletVertices != package.meshletVertexIndices.size())
    {
        Fail("meshlet vertex array size does not match the sum of the meshlet vertex counts");
    }
}

/// @return A byte vector holding the raw bytes of a trivially-copyable vector.
template <typename T>
std::vector<std::uint8_t> RawBytes(const std::vector<T> &data)
{
    std::vector<std::uint8_t> bytes(data.size() * sizeof(T));
    if (!bytes.empty())
    {
        std::memcpy(bytes.data(), data.data(), bytes.size());
    }
    return bytes;
}

std::vector<std::uint8_t> EncodeVertices(const MeshPackage &package)
{
    const std::size_t vertexCount = package.vertices.size();
    const std::size_t vertexSize = sizeof(MeshPackageVertex);
    std::vector<std::uint8_t> encoded(meshopt_encodeVertexBufferBound(vertexCount, vertexSize));
    const std::size_t size = meshopt_encodeVertexBufferLevel(encoded.data(), encoded.size(), package.vertices.data(),
                                                             vertexCount, vertexSize, /*level*/ 2,
                                                             /*version*/ kMeshPackageVertexCodecVersion);
    if (size == 0) Fail("meshoptimizer failed to encode the vertex buffer");
    encoded.resize(size);
    return encoded;
}

std::vector<std::uint8_t> EncodeIndices(const MeshPackage &package)
{
    const std::size_t indexCount = package.indices.size();
    std::vector<std::uint8_t> encoded(meshopt_encodeIndexBufferBound(indexCount, package.vertices.size()));
    const std::size_t size =
        meshopt_encodeIndexBuffer(encoded.data(), encoded.size(), package.indices.data(), indexCount);
    if (size == 0) Fail("meshoptimizer failed to encode the index buffer");
    encoded.resize(size);
    return encoded;
}

struct EncodedMeshlets
{
    std::vector<std::uint8_t> data;
    std::vector<MeshletCodecOffset> offsets;
};

EncodedMeshlets EncodeMeshlets(const MeshPackage &package)
{
    EncodedMeshlets result;
    result.offsets.resize(package.meshlets.size());
    std::vector<std::uint8_t> scratch(
        meshopt_encodeMeshletBound(package.header.meshletMaxVertices, package.header.meshletMaxTriangles));

    for (std::size_t i = 0; i < package.meshlets.size(); ++i)
    {
        const MeshletRecord &meshlet = package.meshlets[i];
        const std::uint32_t *vertices = package.meshletVertexIndices.data() + meshlet.vertexOffset;
        const std::uint8_t *triangles = package.meshletTriangles.data() + meshlet.triangleOffset;
        const std::size_t encodedSize = meshopt_encodeMeshlet(scratch.data(), scratch.size(), vertices,
                                                              meshlet.vertexCount, triangles, meshlet.triangleCount);
        if (encodedSize == 0) Fail("meshoptimizer failed to encode " + MeshletName(i));
        MeshletCodecOffset &offset = result.offsets[i];
        offset.offset = result.data.size();
        offset.size = static_cast<std::uint32_t>(encodedSize);
        offset.reserved = 0;
        result.data.insert(result.data.end(), scratch.begin(),
                           scratch.begin() + static_cast<std::ptrdiff_t>(encodedSize));
    }
    return result;
}

std::vector<std::uint8_t> SerializeImpl(const MeshPackage &package)
{
    ValidatePackageData(package);

    MeshPackageHeader header = package.header;
    std::memcpy(header.magic, kMeshPackageMagic.data(), kMeshPackageMagic.size());
    header.formatVersion = kMeshPackageFormatVersion;
    header.toolMajor = kMeshPackageToolVersionMajor;
    header.toolMinor = kMeshPackageToolVersionMinor;
    header.toolPatch = kMeshPackageToolVersionPatch;
    header.vertexCodecVersion = kMeshPackageVertexCodecVersion;
    header.indexCodecVersion = kMeshPackageIndexCodecVersion;
    header.sectionCount = static_cast<std::uint32_t>(kSectionCount);
    header.meshCount = static_cast<std::uint32_t>(package.meshes.size());
    header.meshletCount = static_cast<std::uint32_t>(package.meshlets.size());
    header.flags = 0;
    header.vertexCount = package.vertices.size();
    header.indexCount = package.indices.size();
    header.triangleCount = package.indices.size() / 3;
    header.meshletVertexCount = package.meshletVertexIndices.size();
    header.meshletTriangleCount = package.meshletTriangles.size() / 3;
    header.contentHash = 0;
    header.sectionDataOffset = AlignUp(sizeof(MeshPackageHeader) + kSectionCount * sizeof(MeshPackageSection), 16);

    EncodedMeshlets encodedMeshlets = EncodeMeshlets(package);
    struct SectionData
    {
        MeshPackageSectionId id;
        std::uint64_t count;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<SectionData> sections;
    sections.push_back({MeshPackageSectionId::Vertices, package.vertices.size(), EncodeVertices(package)});
    sections.push_back({MeshPackageSectionId::Indices, package.indices.size(), EncodeIndices(package)});
    sections.push_back({MeshPackageSectionId::Meshes, package.meshes.size(), RawBytes(package.meshes)});
    sections.push_back({MeshPackageSectionId::Meshlets, package.meshlets.size(), RawBytes(package.meshlets)});
    sections.push_back(
        {MeshPackageSectionId::MeshletCodecOffsets, encodedMeshlets.offsets.size(), RawBytes(encodedMeshlets.offsets)});
    sections.push_back(
        {MeshPackageSectionId::MeshletEncoded, package.meshlets.size(), std::move(encodedMeshlets.data)});

    std::vector<MeshPackageSection> table(kSectionCount);
    std::uint64_t offset = header.sectionDataOffset;
    for (std::size_t i = 0; i < kSectionCount; ++i)
    {
        table[i].id = sections[i].id;
        table[i].flags = 0;
        table[i].offset = offset;
        table[i].size = sections[i].bytes.size();
        table[i].count = sections[i].count;
        offset = AlignUp(offset + sections[i].bytes.size(), 16);
    }
    if (offset > std::numeric_limits<std::size_t>::max())
    {
        Fail("serialized package size does not fit this address space");
    }

    std::vector<std::uint8_t> output(static_cast<std::size_t>(offset), 0);
    std::memcpy(output.data(), &header, sizeof(header));
    std::memcpy(output.data() + sizeof(header), table.data(), table.size() * sizeof(MeshPackageSection));
    for (std::size_t i = 0; i < kSectionCount; ++i)
    {
        if (!sections[i].bytes.empty())
        {
            std::memcpy(output.data() + table[i].offset, sections[i].bytes.data(), sections[i].bytes.size());
        }
    }

    header.contentHash =
        Detail::HashSkipping(output, offsetof(MeshPackageHeader, contentHash), sizeof(header.contentHash));
    std::memcpy(output.data(), &header, sizeof(header));
    return output;
}

constexpr std::size_t SectionIndex(MeshPackageSectionId id) { return static_cast<std::size_t>(id) - 1; }

struct ParsedSections
{
    std::array<MeshPackageSection, kSectionCount> entries{};
    std::array<bool, kSectionCount> present{};
};

const MeshPackageSection &Section(const ParsedSections &sections, MeshPackageSectionId id)
{
    return sections.entries[SectionIndex(id)];
}

MeshPackage ParseImpl(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < sizeof(MeshPackageHeader)) Fail("truncated header");
    MeshPackageHeader header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (std::memcmp(header.magic, kMeshPackageMagic.data(), kMeshPackageMagic.size()) != 0) Fail("bad magic");
    if (header.formatVersion != kMeshPackageFormatVersion)
    {
        Fail("unsupported format version " + std::to_string(header.formatVersion) + " (this loader supports " +
             std::to_string(kMeshPackageFormatVersion) + ")");
    }
    if (header.vertexCodecVersion > kMeshPackageVertexCodecVersion ||
        header.indexCodecVersion > kMeshPackageIndexCodecVersion)
    {
        Fail("unsupported meshoptimizer codec version in the header");
    }
    if (header.flags != 0) Fail("v1 header flags must be zero");
    const std::uint64_t storedHash = header.contentHash;
    const std::uint64_t computedHash =
        Detail::HashSkipping(bytes, offsetof(MeshPackageHeader, contentHash), sizeof(header.contentHash));
    if (storedHash != computedHash) Fail("content hash mismatch");

    if (header.sectionCount != kSectionCount) Fail("section count is not the v1 count of 6");
    const std::uint64_t expectedDataOffset =
        AlignUp(sizeof(MeshPackageHeader) + kSectionCount * sizeof(MeshPackageSection), 16);
    if (header.sectionDataOffset != expectedDataOffset) Fail("sectionDataOffset does not describe the v1 layout");
    if (bytes.size() < header.sectionDataOffset) Fail("truncated section table");
    const std::size_t tableOffset = sizeof(MeshPackageHeader);
    if (bytes.size() < tableOffset + kSectionCount * sizeof(MeshPackageSection)) Fail("truncated section table");

    ParsedSections parsed;
    for (std::size_t i = 0; i < kSectionCount; ++i)
    {
        MeshPackageSection section{};
        std::memcpy(&section, bytes.data() + tableOffset + i * sizeof(MeshPackageSection), sizeof(section));
        const std::uint32_t rawId = static_cast<std::uint32_t>(section.id);
        if (rawId < 1 || rawId > kSectionCount) Fail("unknown section id " + std::to_string(rawId));
        if (parsed.present[SectionIndex(section.id)]) Fail("duplicate section id " + std::to_string(rawId));
        if (section.flags != 0) Fail("section " + std::to_string(rawId) + " has unsupported flags");
        if ((section.offset % 16) != 0) Fail("section " + std::to_string(rawId) + " is not 16-byte aligned");
        if (section.offset < header.sectionDataOffset)
            Fail("section " + std::to_string(rawId) + " overlaps the header");
        if (section.size == 0) Fail("section " + std::to_string(rawId) + " is empty");
        if (section.offset > bytes.size() || section.size > bytes.size() - section.offset)
        {
            Fail("section " + std::to_string(rawId) + " lies outside the file");
        }
        parsed.entries[SectionIndex(section.id)] = section;
        parsed.present[SectionIndex(section.id)] = true;
    }
    for (std::size_t i = 0; i < kSectionCount; ++i)
    {
        if (!parsed.present[i]) Fail("missing section " + std::to_string(i + 1));
    }

    std::array<std::size_t, kSectionCount> order{};
    for (std::size_t i = 0; i < kSectionCount; ++i) order[i] = i;
    std::sort(order.begin(), order.end(),
              [&parsed](std::size_t a, std::size_t b) { return parsed.entries[a].offset < parsed.entries[b].offset; });
    if (parsed.entries[order[0]].offset != header.sectionDataOffset)
    {
        Fail("first section does not start at sectionDataOffset");
    }
    std::uint64_t previousEnd = header.sectionDataOffset;
    for (std::size_t i = 0; i < kSectionCount; ++i)
    {
        const MeshPackageSection &section = parsed.entries[order[i]];
        if (section.offset < previousEnd) Fail("sections overlap");
        previousEnd = section.offset + section.size;
    }
    if (bytes.size() != AlignUp(previousEnd, 16)) Fail("file size does not match the section layout");

    const MeshPackageSection &verticesSection = Section(parsed, MeshPackageSectionId::Vertices);
    const MeshPackageSection &indicesSection = Section(parsed, MeshPackageSectionId::Indices);
    const MeshPackageSection &meshesSection = Section(parsed, MeshPackageSectionId::Meshes);
    const MeshPackageSection &meshletsSection = Section(parsed, MeshPackageSectionId::Meshlets);
    const MeshPackageSection &codecSection = Section(parsed, MeshPackageSectionId::MeshletCodecOffsets);
    const MeshPackageSection &encodedSection = Section(parsed, MeshPackageSectionId::MeshletEncoded);

    if (verticesSection.count != header.vertexCount || header.vertexCount == 0)
        Fail("vertex count does not match the header");
    if (indicesSection.count != header.indexCount || header.indexCount == 0)
        Fail("index count does not match the header");
    if (meshesSection.count != header.meshCount || header.meshCount == 0) Fail("mesh count does not match the header");
    if (meshletsSection.count != header.meshletCount || header.meshletCount == 0)
    {
        Fail("meshlet count does not match the header");
    }
    if (codecSection.count != header.meshletCount) Fail("meshlet codec offset count does not match the header");
    if (encodedSection.count != header.meshletCount) Fail("encoded meshlet count does not match the header");
    if (meshesSection.size != meshesSection.count * sizeof(MeshRecord))
        Fail("mesh section size does not match its count");
    if (meshletsSection.size != meshletsSection.count * sizeof(MeshletRecord))
    {
        Fail("meshlet section size does not match its count");
    }
    if (codecSection.size != codecSection.count * sizeof(MeshletCodecOffset))
    {
        Fail("meshlet codec table size does not match its count");
    }
    RequireCountFitsU32(header.vertexCount, "vertex count");
    RequireCountFitsU32(header.indexCount, "index count");
    RequireCountFitsU32(header.meshletVertexCount, "meshlet vertex count");
    RequireCountFitsU32(header.meshletTriangleCount, "meshlet triangle count");
    if ((header.indexCount % 3) != 0) Fail("index count is not a multiple of three");

    MeshPackage package;
    package.header = header;
    package.vertices.resize(static_cast<std::size_t>(header.vertexCount));
    if (meshopt_decodeVertexBuffer(package.vertices.data(), package.vertices.size(), sizeof(MeshPackageVertex),
                                   bytes.data() + verticesSection.offset, verticesSection.size) != 0)
    {
        Fail("vertex stream decode failed");
    }
    package.indices.resize(static_cast<std::size_t>(header.indexCount));
    if (meshopt_decodeIndexBuffer(package.indices.data(), package.indices.size(), sizeof(std::uint32_t),
                                  bytes.data() + indicesSection.offset, indicesSection.size) != 0)
    {
        Fail("index stream decode failed");
    }

    package.meshes.resize(static_cast<std::size_t>(header.meshCount));
    std::memcpy(package.meshes.data(), bytes.data() + meshesSection.offset, meshesSection.size);
    package.meshlets.resize(static_cast<std::size_t>(header.meshletCount));
    std::memcpy(package.meshlets.data(), bytes.data() + meshletsSection.offset, meshletsSection.size);
    std::vector<MeshletCodecOffset> codecOffsets(static_cast<std::size_t>(header.meshletCount));
    std::memcpy(codecOffsets.data(), bytes.data() + codecSection.offset, codecSection.size);

    package.meshletVertexIndices.resize(static_cast<std::size_t>(header.meshletVertexCount));
    // meshopt_decodeMeshlet writes its tail in 32-bit units: its contract is `align(triangle_count * 3, 4)`
    // bytes of destination per meshlet, so the last meshlet may write up to 3 bytes past its own data.
    // Reserve that slack for the decode loop and trim back to the exact size below, so the write stays
    // inside the allocation and the range checks keep seeing the real byte count. Without it a stream
    // whose byte count is not a multiple of four (five 1-triangle meshlets = 15 bytes) overran the
    // vector by one byte; the MSVC debug heap reports that on free, glibc never did.
    const std::size_t triangleBytes = static_cast<std::size_t>(header.meshletTriangleCount) * 3;
    package.meshletTriangles.resize(triangleBytes + 3);
    for (std::size_t i = 0; i < package.meshlets.size(); ++i)
    {
        const MeshletRecord &meshlet = package.meshlets[i];
        const std::string name = MeshletName(i);
        if (meshlet.vertexCount == 0 || meshlet.vertexCount > header.meshletMaxVertices)
        {
            Fail(name + " vertex count is outside the header profile");
        }
        if (meshlet.triangleCount == 0 || meshlet.triangleCount > header.meshletMaxTriangles)
        {
            Fail(name + " triangle count is outside the header profile");
        }
        if (static_cast<std::uint64_t>(meshlet.vertexOffset) + meshlet.vertexCount >
            package.meshletVertexIndices.size())
        {
            Fail(name + " vertex range is outside the meshlet vertex array");
        }
        if (static_cast<std::uint64_t>(meshlet.triangleOffset) + static_cast<std::uint64_t>(meshlet.triangleCount) * 3 >
            package.meshletTriangles.size())
        {
            Fail(name + " triangle range is outside the meshlet triangle array");
        }
        if (codecOffsets[i].reserved != 0) Fail(name + " codec offset has a non-zero reserved field");
        if (codecOffsets[i].offset > encodedSection.size ||
            codecOffsets[i].size > encodedSection.size - codecOffsets[i].offset)
        {
            Fail(name + " encoded bytes are outside the encoded meshlet section");
        }
        if (meshopt_decodeMeshlet(
                package.meshletVertexIndices.data() + meshlet.vertexOffset, meshlet.vertexCount, sizeof(std::uint32_t),
                package.meshletTriangles.data() + meshlet.triangleOffset, meshlet.triangleCount, 3,
                bytes.data() + encodedSection.offset + codecOffsets[i].offset, codecOffsets[i].size) != 0)
        {
            Fail(name + " decode failed");
        }
    }
    package.meshletTriangles.resize(triangleBytes);

    if (header.triangleCount != package.indices.size() / 3)
    {
        Fail("triangle count does not match the index stream");
    }
    ValidatePackageData(package);
    return package;
}

}  // namespace

std::vector<std::uint8_t> SerializeMeshPackage(const MeshPackage &package)
{
    try
    {
        return SerializeImpl(package);
    }
    catch (const std::runtime_error &error)
    {
        throw std::runtime_error("MeshPackage: " + std::string(error.what()));
    }
}

MeshPackage ParseMeshPackage(std::span<const std::uint8_t> bytes)
{
    try
    {
        return ParseImpl(bytes);
    }
    catch (const std::runtime_error &error)
    {
        throw std::runtime_error("MeshPackage: " + std::string(error.what()));
    }
}

void SaveMeshPackage(const MeshPackage &package, const std::filesystem::path &path)
{
    const std::vector<std::uint8_t> bytes = SerializeMeshPackage(package);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        throw std::runtime_error("MeshPackage: cannot open '" + path.string() + "' for writing");
    }
    output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!output)
    {
        throw std::runtime_error("MeshPackage: failed while writing '" + path.string() + "'");
    }
}

MeshPackage LoadMeshPackage(const std::filesystem::path &path)
{
    try
    {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input)
        {
            throw std::runtime_error("cannot open file");
        }
        const std::streampos end = input.tellg();
        if (end < 0) throw std::runtime_error("cannot determine file size");
        input.seekg(0, std::ios::beg);
        if (static_cast<std::uint64_t>(end) > std::numeric_limits<std::size_t>::max())
        {
            throw std::runtime_error("file size does not fit this address space");
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
        if (!bytes.empty())
        {
            input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!input) throw std::runtime_error("failed while reading file");
        }
        return ParseImpl(bytes);
    }
    catch (const std::runtime_error &error)
    {
        throw std::runtime_error("MeshPackage: '" + path.string() + "': " + std::string(error.what()));
    }
}
}  // namespace Muyo::Assets
