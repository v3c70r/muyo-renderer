#pragma once
/// @file
/// @brief Versioned on-disk meshlet package: structures, magic, section ids and load/save entry points.
///
/// The package is the product of the offline meshlet compiler (`muyo_assetc`). glTF remains the source
/// of node transforms, materials and textures; this file owns the GPU geometry layout: decoded vertex
/// and index streams, one material-homogeneous mesh per glTF primitive, and meshlet records with their
/// culling bounds. The file stores the vertex, index and per-meshlet streams compressed with
/// meshoptimizer's codecs; the loader decodes them into the vectors below.
///
/// The format is little-endian and fixed-layout (every structure here is static_asserted). Section data
/// is 16-byte aligned. `contentHash` is FNV-1a 64 over the whole file with its own field excluded, so
/// truncation or any byte change is rejected. `sourceHash` records the glTF source and its
/// loaded binary buffers for provenance; it is not checked by the loader because the source is not
/// part of the package.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace Muyo::Assets
{
/// File signature, including the terminating NUL so the eight bytes are unambiguous.
inline constexpr std::array<char, 8> kMeshPackageMagic{'M', 'U', 'Y', 'O', 'M', 'S', 'H', '\0'};

/// Format version written by this build and accepted by the loader.
inline constexpr std::uint32_t kMeshPackageFormatVersion = 1;
/// Compiler identity recorded in the header; independent of the format version.
inline constexpr std::uint32_t kMeshPackageToolVersionMajor = 1;
inline constexpr std::uint32_t kMeshPackageToolVersionMinor = 0;
inline constexpr std::uint32_t kMeshPackageToolVersionPatch = 0;
/// meshoptimizer codec versions this format pins the compressed sections to.
inline constexpr std::uint32_t kMeshPackageVertexCodecVersion = 1;
inline constexpr std::uint32_t kMeshPackageIndexCodecVersion = 1;

/// `MeshPackageHeader::builderFlags`: how the meshlet partition was built. The output is still
/// self-describing, but an A/B experiment needs to tell a Flex partition from a Spatial one and know
/// the optimize level. Mode values match `MeshletBuildMode` (Flexible = 0, Spatial = 1).
inline constexpr std::uint32_t kMeshPackageBuilderModeMask = 0x3u;
inline constexpr std::uint32_t kMeshPackageBuilderModeFlexible = 0u;
inline constexpr std::uint32_t kMeshPackageBuilderModeSpatial = 1u;
inline constexpr std::uint32_t kMeshPackageBuilderOptimizeShift = 8u;
inline constexpr std::uint32_t kMeshPackageBuilderOptimizeMask = 0xFu;
inline constexpr std::uint32_t kMeshPackageBuilderKnownMask =
    kMeshPackageBuilderModeMask | (kMeshPackageBuilderOptimizeMask << kMeshPackageBuilderOptimizeShift);

/// Material index used for a primitive without a glTF material.
inline constexpr std::uint32_t kInvalidMaterialIndex = 0xFFFFFFFFu;

/// Bits stored in `MeshRecord::flags` and `MeshletRecord::flags`.
enum class MeshFlag : std::uint32_t
{
    DoubleSided = 1u << 0,  ///< glTF material is double-sided: normal-cone culling must be off.
    AlphaMask = 1u << 1,    ///< glTF alphaMode is MASK: alpha-tested; not a solid occluder.
    AlphaBlend = 1u << 2,   ///< glTF alphaMode is BLEND: transparent; not a solid occluder.
};

/// @param flag Flag bit to convert.
/// @return The bit pattern stored in the package.
constexpr std::uint32_t ToBits(MeshFlag flag) { return static_cast<std::uint32_t>(flag); }

/// @param flags Packed flags from a mesh or meshlet record.
/// @param flag Flag to test.
/// @return True when the bit is set.
constexpr bool HasMeshFlag(std::uint32_t flags, MeshFlag flag) { return (flags & ToBits(flag)) != 0U; }

/// A vertex stream entry. Every field is a float so the layout is independent of GLM/ABI choices.
///
/// The meshlet compiler preserves the attributes the renderer's geometry and material paths need:
/// positions for culling and BLAS, normals and tangents for shading, one vertex colour, and two UV sets.
/// Missing glTF attributes are zero-filled, except COLOR_0 which defaults to opaque white.
struct MeshPackageVertex
{
    float position[3];  ///< XYZ position, in the glTF mesh's local space.
    float normal[3];    ///< XYZ normal.
    float tangent[4];   ///< XYZ tangent and handedness W, or zero when the source has no TANGENT.
    float color[4];     ///< RGBA vertex colour, white when the source has no COLOR_0.
    float uv0[2];       ///< First texture coordinate set.
    float uv1[2];       ///< Second texture coordinate set, or zero when the source has no TEXCOORD_1.
};

/// An axis-aligned local-space box.
struct MeshPackageAabb
{
    float min[3];  ///< Lower corner.
    float max[3];  ///< Upper corner.
};

/// Bounding sphere and normal cone for one meshlet, in the glTF mesh's local space.
///
/// The values are exactly meshopt_Bounds: use the sphere for frustum/occlusion culling and the cone for
/// backface culling (disabled for the DoubleSided flag). `coneCutoff` is the cosine of the half-angle.
struct MeshletBounds
{
    float center[3];    ///< Bounding-sphere centre.
    float radius;       ///< Bounding-sphere radius.
    float coneApex[3];  ///< Normal-cone apex.
    float coneAxis[3];  ///< Normal-cone axis.
    float coneCutoff;   ///< Cosine of the cone half-angle.
};

/// One glTF primitive compiled into a material-homogeneous mesh.
///
/// A glTF mesh may have several primitives, so the package's mesh count is the primitive count, not the
/// glTF mesh count. `sourceMeshIndex` and `sourcePrimitiveIndex` recover that mapping for a scene importer
/// that still reads node transforms from glTF.
struct MeshRecord
{
    std::uint32_t firstIndex;            ///< Offset into the decoded global index buffer.
    std::uint32_t indexCount;            ///< Number of indices (always a multiple of three).
    std::uint32_t vertexOffset;          ///< Offset into the decoded global vertex buffer.
    std::uint32_t vertexCount;           ///< Number of vertices in this primitive's range.
    std::uint32_t meshletOffset;         ///< Offset into the meshlet records.
    std::uint32_t meshletCount;          ///< Number of meshlets in that range.
    std::uint32_t materialIndex;         ///< glTF material index, or `kInvalidMaterialIndex`.
    std::uint32_t sourceMeshIndex;       ///< Index in glTF `meshes`.
    std::uint32_t sourcePrimitiveIndex;  ///< Index of the primitive within that glTF mesh.
    std::uint32_t flags;                 ///< MeshFlag bits of the primitive's material.
    MeshPackageAabb bounds;              ///< Local-space bounds of the primitive's vertices.
};

/// One meshlet within a compiled mesh.
struct MeshletRecord
{
    std::uint32_t vertexOffset;    ///< Offset into the decoded meshlet-vertex-index array.
    std::uint32_t triangleOffset;  ///< Offset into the decoded meshlet-triangle byte array.
    std::uint32_t vertexCount;     ///< Number of meshlet vertices (at most 256).
    std::uint32_t triangleCount;   ///< Number of triangles (at most 256).
    std::uint32_t meshIndex;       ///< Owning compiled mesh record.
    std::uint32_t materialIndex;   ///< Material index copied from the owning mesh.
    std::uint32_t flags;           ///< MeshFlag bits copied from the owning mesh.
    MeshletBounds bounds;          ///< Sphere and cone in the owning mesh's local space.
};

/// Section identifiers. A v1 file contains exactly these six sections.
enum class MeshPackageSectionId : std::uint32_t
{
    Vertices = 1,             ///< Meshoptimizer-encoded global vertices.
    Indices = 2,              ///< Meshoptimizer-encoded global indices.
    Meshes = 3,               ///< Raw MeshRecord array.
    Meshlets = 4,             ///< Raw MeshletRecord array.
    MeshletCodecOffsets = 5,  ///< Raw MeshletCodecOffset array, one per meshlet.
    MeshletEncoded = 6,       ///< Concatenated meshoptimizer-encoded meshlets.
};

/// One entry in the section table at the start of the file.
struct MeshPackageSection
{
    MeshPackageSectionId id;  ///< Section identifier.
    std::uint32_t flags;      ///< Zero in v1; reserved for section-specific versioning.
    std::uint64_t offset;     ///< Absolute file offset; 16-byte aligned.
    std::uint64_t size;       ///< Byte length of the section payload.
    std::uint64_t count;      ///< Element count the section describes (codec blobs use meshletCount).
};

/// Offset and size of one encoded meshlet within the `MeshletEncoded` section.
struct MeshletCodecOffset
{
    std::uint64_t offset;    ///< Offset relative to the start of the MeshletEncoded section.
    std::uint32_t size;      ///< Encoded byte length.
    std::uint32_t reserved;  ///< Must be zero.
};

/// Fixed file header. The section table follows immediately; the first section starts at
/// `sectionDataOffset`.
struct MeshPackageHeader
{
    char magic[8];                       ///< Must equal `kMeshPackageMagic`.
    std::uint32_t formatVersion;         ///< Must equal `kMeshPackageFormatVersion`.
    std::uint32_t toolMajor;             ///< Compiler major version.
    std::uint32_t toolMinor;             ///< Compiler minor version.
    std::uint32_t toolPatch;             ///< Compiler patch version.
    std::uint32_t vertexCodecVersion;    ///< meshoptimizer vertex codec version.
    std::uint32_t indexCodecVersion;     ///< meshoptimizer index codec version.
    std::uint32_t meshletMaxVertices;    ///< Profile maximum; every meshlet respects it.
    std::uint32_t meshletMaxTriangles;   ///< Profile maximum; every meshlet respects it.
    std::uint32_t sectionCount;          ///< Must be 6 for v1.
    std::uint32_t materialCount;         ///< glTF material count; material indices are below it.
    std::uint32_t meshCount;             ///< Compiled mesh (glTF primitive) count.
    std::uint32_t meshletCount;          ///< Meshlet record count.
    std::uint32_t flags;                 ///< Zero in v1; reserved for format-wide options.
    std::uint32_t builderFlags;          ///< Partition builder settings; see kMeshPackageBuilder*.
    std::uint64_t vertexCount;           ///< Decoded vertex count.
    std::uint64_t indexCount;            ///< Decoded index count.
    std::uint64_t triangleCount;         ///< Total triangles.
    std::uint64_t meshletVertexCount;    ///< Decoded meshlet-vertex-index count.
    std::uint64_t meshletTriangleCount;  ///< Decoded meshlet triangle count (three bytes each).
    std::uint64_t sourceHash;            ///< FNV-1a 64 of the glTF source and its binary buffers.
    std::uint64_t contentHash;           ///< FNV-1a 64 of the file with this field excluded.
    std::uint64_t sectionDataOffset;     ///< Absolute offset of the first section.
};

/// A loaded package. During compilation the header carries only the metadata the compiler knows
/// (`meshletMax*`, `materialCount`, `sourceHash`, flags); serialization fills the rest.
struct MeshPackage
{
    MeshPackageHeader header{};                       ///< File metadata; counts/offsets are set on save/load.
    std::vector<MeshPackageVertex> vertices;          ///< Decoded global vertex stream.
    std::vector<std::uint32_t> indices;               ///< Decoded global index stream.
    std::vector<MeshRecord> meshes;                   ///< Per-primitive records.
    std::vector<MeshletRecord> meshlets;              ///< Meshlet records.
    std::vector<std::uint32_t> meshletVertexIndices;  ///< Meshlet vertex references (global vertex indices).
    std::vector<std::uint8_t> meshletTriangles;       ///< Three meshlet-local one-byte indices per triangle.
};

/// @return True when `value` is a supported meshlet profile maximum (meshoptimizer's codecs cap both
///         counts at 256, and a meshlet needs at least three vertices and one triangle).
inline constexpr bool IsSupportedMeshletMaxVertices(std::uint32_t value) { return value >= 3 && value <= 256; }
inline constexpr bool IsSupportedMeshletMaxTriangles(std::uint32_t value) { return value >= 1 && value <= 256; }

static_assert(sizeof(MeshPackageVertex) == 72, "MeshPackageVertex is a fixed 72-byte file layout");
static_assert(sizeof(MeshPackageAabb) == 24, "MeshPackageAabb is a fixed 24-byte file layout");
static_assert(sizeof(MeshletBounds) == 44, "MeshletBounds is a fixed 44-byte file layout");
static_assert(sizeof(MeshRecord) == 64, "MeshRecord is a fixed 64-byte file layout");
static_assert(sizeof(MeshletRecord) == 72, "MeshletRecord is a fixed 72-byte file layout");
static_assert(sizeof(MeshletCodecOffset) == 16, "MeshletCodecOffset is a fixed 16-byte file layout");
static_assert(sizeof(MeshPackageSection) == 32, "MeshPackageSection is a fixed 32-byte file layout");
static_assert(sizeof(MeshPackageHeader) == 128, "MeshPackageHeader is a fixed 128-byte file layout");

/// Serialize a package to its v1 byte form and recompute counts, the section table and hashes.
///
/// @param package Package to serialize. Its vectors and profile are validated; the header's derived
///        fields are replaced.
/// @return The complete file bytes.
/// @throws std::runtime_error when the package is inconsistent or a meshoptimizer encode fails.
std::vector<std::uint8_t> SerializeMeshPackage(const MeshPackage& package);

/// Parse and validate a v1 package from bytes.
///
/// @param bytes Complete file bytes.
/// @return The decoded package with a fully populated header.
/// @throws std::runtime_error when the magic, version, checksum, section layout, compressed stream or
///         any index range is invalid. The message names the condition.
MeshPackage ParseMeshPackage(std::span<const std::uint8_t> bytes);

/// Write a package to a file, replacing any existing file.
/// @throws std::runtime_error when serialization fails or the file cannot be opened/written.
void SaveMeshPackage(const MeshPackage& package, const std::filesystem::path& path);

/// Load a package from a file.
/// @throws std::runtime_error when the file cannot be read or fails validation; the message names the path.
MeshPackage LoadMeshPackage(const std::filesystem::path& path);
}  // namespace Muyo::Assets
