#pragma once
/// @file
/// @brief Offline glTF-to-meshlet-package compiler used by the `muyo_assetc` tool.

#include <cstdint>
#include <filesystem>

#include "MeshPackage.h"

namespace Muyo::Assets
{
/// Meshlet builder selection. Both are stable meshoptimizer APIs that produce meshlets from a triangle
/// list; `Flexible` balances group sizes and normal cones, `Spatial` also clusters for ray-tracing locality.
enum class MeshletBuildMode : std::uint8_t
{
    Flexible,  ///< `meshopt_buildMeshletsFlex` with cone weighting and split factor 2.
    Spatial,   ///< `meshopt_buildMeshletsSpatial`, for ray-query/trace locality.
};

/// Parameters of one meshlet-compilation run.
struct MeshletBuildOptions
{
    /// Maximum vertices per meshlet. meshoptimizer's meshlet codec caps this at 256.
    std::uint32_t maxVertices = 64;
    /// Maximum triangles per meshlet. The codec caps this at 256; 126 is the block-compressed triangle
    /// byte-array size limit that makes this a common profile.
    std::uint32_t maxTriangles = 126;
    /// Builder variant.
    MeshletBuildMode mode = MeshletBuildMode::Flexible;
    /// meshoptimizer optimize level for each meshlet (0..9). Higher levels improve compression at the
    /// cost of compile time; 3 is the documented sweet spot.
    std::uint8_t optimizeLevel = 3;
};

/// Compile all triangle primitives of a glTF or GLB file into one material-homogeneous mesh package.
///
/// Node transforms, materials and textures remain in the glTF; the package owns the GPU geometry layout.
/// Primitives are compiled in glTF mesh/primitive order. Meshes are not merged or deduplicated, and the
/// result is deterministic for a given source and compiler version.
///
/// @param source glTF 2.0 ASCII/binary file. Its buffers (external or embedded) must be readable.
/// @param options Meshlet profile and builder selection.
/// @return The compiled package with meshlet records, decoded source streams and bounds. The header's
///         profile, material count and source hash are set; serialization fills the derived counts.
/// @throws std::runtime_error when the file is missing, malformed, uses an unsupported primitive/accessor
///         form, or a meshoptimizer stage fails. The message names the input and the glTF entity.
MeshPackage CompileGltfToMeshPackage(const std::filesystem::path& source, const MeshletBuildOptions& options = {});
}  // namespace Muyo::Assets
