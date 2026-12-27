#pragma once
// GPU data and push blocks for renderer GPU-driven meshlet geometry (#34, Muyo M1).
//
// The CPU side of these records is mirrored in
// src/RenderResources/MeshletScene.{h,cpp} and src/RenderResources/MeshletVisibilityPass.{h,cpp}; every
// struct here is a flat vector/scalar layout so the Slang std430 stride and the C++ byte layout agree
// without array-typed members. Meshlet bounds are copied from the offline package's meshoptimizer bounds:
// `sphere` and the normal cone are both in the owning mesh's local space.

#include "../Types.h"

/// Meshlet profile compiled into the mesh pipeline. Packages with a larger profile are rejected before
/// they reach the GPU; the default 64v/126t profile fits every supported RADV row.
static const GPU_UINT MESHLET_MAX_VERTICES = 64;
static const GPU_UINT MESHLET_MAX_TRIANGLES = 126;
/// Threads per mesh workgroup. One workgroup emits one meshlet.
static const GPU_UINT MESHLET_WORKGROUP_SIZE = 32;

/// MeshFlag bits copied from the package (see src/Assets/MeshPackage.h). Kept here so the culling
/// shader does not depend on the offline header.
static const GPU_UINT MESHLET_FLAG_DOUBLE_SIDED = 1u << 0;
static const GPU_UINT MESHLET_FLAG_ALPHA_MASK = 1u << 1;
static const GPU_UINT MESHLET_FLAG_ALPHA_BLEND = 1u << 2;

/// Record-level flags in `MeshletGpuRecord.info.w` (#49). A dynamic meshlet's bounds come from the
/// consumer, not the offline compiler, so its rest-pose normal cone is stale: the cull keeps the
/// sphere (refreshed or inflated by the consumer) and skips the cone test.
static const GPU_UINT MESHLET_RECORD_FLAG_DYNAMIC = 1u << 0;

/// Cut-out (AlphaMask) workgroup profile (#48). The cut-out mesh shader emits unshared vertices so
/// the flat triangle ID can travel as a vertex attribute: 3 vertices per triangle, so 64 triangles
/// need 192 vertices, inside the 256-vertex / 256-primitive floor of VK_EXT_mesh_shader. A 126t
/// meshlet is drawn by two workgroups; the cull emits one command per slice.
static const GPU_UINT MESHLET_CUTOUT_MAX_TRIANGLES = 64;
static const GPU_UINT MESHLET_CUTOUT_MAX_VERTICES = MESHLET_CUTOUT_MAX_TRIANGLES * 3;

/// Sentinel in the visibility meshlet target for a pixel no meshlet covered.
static const GPU_UINT MESHLET_VISIBILITY_BACKGROUND = 0xFFFFFFFFu;
/// Target 1 packs the local triangle ID into the top 8 bits and the instance ID into the low 24 bits.
static const GPU_UINT MESHLET_TRIANGLE_ID_SHIFT = 24;
static const GPU_UINT MESHLET_INSTANCE_ID_BITS = 24;
static const GPU_UINT MESHLET_INSTANCE_ID_MASK = 0x00FFFFFFu;

/// One meshlet in the GPU stream. Every field is a 16-byte vector, so the Slang std430 layout and the
/// C++ layout are both 80 bytes with no implicit padding surprises.
struct MeshletGpuRecord
{
    /// x = offset into meshletVertexIndices, y = offset into the packed triangle array,
    /// z = vertex count, w = triangle count.
    GPU_UINT4 range;
    /// x = global mesh index, y = glTF material index, z = MeshFlag bits, w = reserved.
    GPU_UINT4 info;
    /// xyz = bounding-sphere centre in mesh-local space, w = radius.
    GPU_FLOAT4 sphere;
    /// xyz = normal-cone apex in mesh-local space, w = cone cutoff (cos of half-angle).
    GPU_FLOAT4 coneApex;
    /// xyz = normal-cone axis in mesh-local space, w = reserved.
    GPU_FLOAT4 coneAxis;
};

/// One per-instance world transform. The meshlets of an instance are drawn through that transform.
struct MeshletInstance
{
    GPU_MAT4 world;
};

/// A candidate or emitted draw: the meshlet and instance it refers to, plus the mesh/material identity
/// for later resolve/debug output. The visibility pass only consumes meshletIndex and instanceIndex.
struct MeshletDrawData
{
    GPU_UINT meshletIndex;
    GPU_UINT instanceIndex;
    GPU_UINT meshIndex;
    GPU_UINT materialIndex;
};

/// One cut-out workgroup: a slice of one AlphaMask meshlet, emitted by meshletCull into the cut-out
/// stream. `triangleBase` is the meshlet-local first triangle of the slice.
struct MeshletCutoutDrawData
{
    GPU_UINT meshletIndex;
    GPU_UINT instanceIndex;
    GPU_UINT triangleBase;
    GPU_UINT materialIndex;
};

/// Matches VkDrawMeshTasksIndirectCommandEXT; one mesh workgroup per emitted command.
struct MeshTaskCommand
{
    GPU_UINT groupCountX;
    GPU_UINT groupCountY;
    GPU_UINT groupCountZ;
};

/// Push block for the meshlet culling compute node. All buffer handles are descriptor-heap indices
/// bound by the render graph; the geometry arrays are read from a fixed heap slot, not runtime-indexed
/// heap-handle arrays (the Mesa 26.2 RADV limitation noted in issue #34).
struct MeshletCullPush
{
    /// World-space frustum planes (left, right, bottom, top, near, far), inward normals, normalized.
    GPU_FLOAT4 frustumPlanes[6];
    /// xyz = world-space camera position used by the normal-cone test; w = reserved.
    GPU_FLOAT4 cameraPosition;
    GPU_UINT2 candidates;
    GPU_UINT2 instances;
    GPU_UINT2 meshlets;
    GPU_UINT2 commands;
    GPU_UINT2 count;
    GPU_UINT2 drawData;
    GPU_UINT candidateCount;
    GPU_UINT maxCommands;
    /// Cut-out stream (#48). Handles are valid only when `cutoutMaxCommands` is non-zero; a scene
    /// without AlphaMask candidates declares no cut-out buffers and the shader never touches them.
    GPU_UINT2 cutoutCommands;
    GPU_UINT2 cutoutCount;
    GPU_UINT2 cutoutDrawData;
    GPU_UINT cutoutMaxCommands;
    GPU_UINT padding0;
};

/// Push block for the mesh-shader visibility node. viewProj is the reversed-Z [0,1] projection times
/// the view matrix; all buffer handles are fixed descriptor-heap slots.
struct MeshletMeshPush
{
    GPU_MAT4 viewProj;
    GPU_UINT2 drawData;
    GPU_UINT2 instances;
    GPU_UINT2 meshlets;
    GPU_UINT2 meshletVertexIndices;
    GPU_UINT2 meshletTriangles;
    GPU_UINT2 positions;
};

/// Push block for the cut-out mesh-shader node (#48). The alpha test happens in this node's fragment
/// stage: a texel below `alphaCutoff` discards, so the pixel keeps whatever nearer-or-behind
/// geometry already wrote. The mask is one sampled image plus one sampler-heap slot.
struct MeshletCutoutPush
{
    GPU_MAT4 viewProj;
    GPU_UINT2 cutoutDrawData;
    GPU_UINT2 instances;
    GPU_UINT2 meshlets;
    GPU_UINT2 meshletVertexIndices;
    GPU_UINT2 meshletTriangles;
    GPU_UINT2 positions;
    GPU_UINT2 uvs;
    GPU_UINT2 alphaMask;
    GPU_UINT2 alphaSampler;
    GPU_FLOAT alphaCutoff;
    GPU_UINT padding0;
    GPU_UINT padding1;
    GPU_UINT padding2;
};

#if !defined(SHADER_CODE)
#include <cstddef>

static_assert(sizeof(MeshletGpuRecord) == 80, "MeshletGpuRecord must match the 80-byte std430 layout");
static_assert(MESHLET_CUTOUT_MAX_VERTICES <= 256 && MESHLET_CUTOUT_MAX_TRIANGLES <= 256,
              "the cut-out profile must fit the VK_EXT_mesh_shader output floor");
static_assert(MESHLET_MAX_VERTICES <= 255, "local vertex indices are packed in one byte");
static_assert(MESHLET_MAX_TRIANGLES <= 255, "the per-primitive triangle ID is packed in one byte");
static_assert(MESHLET_WORKGROUP_SIZE == 32, "meshletVisibility.mesh.heap declares numthreads(32,1,1)");
static_assert(offsetof(MeshletGpuRecord, range) == 0, "MeshletGpuRecord range offset");
static_assert(offsetof(MeshletGpuRecord, info) == 16, "MeshletGpuRecord info offset");
static_assert(offsetof(MeshletGpuRecord, sphere) == 32, "MeshletGpuRecord sphere offset");
static_assert(offsetof(MeshletGpuRecord, coneApex) == 48, "MeshletGpuRecord coneApex offset");
static_assert(offsetof(MeshletGpuRecord, coneAxis) == 64, "MeshletGpuRecord coneAxis offset");
static_assert(sizeof(MeshletInstance) == 64, "MeshletInstance must match the 64-byte std430 layout");
static_assert(sizeof(MeshletDrawData) == 16, "MeshletDrawData must match the 16-byte std430 layout");
static_assert(sizeof(MeshletCutoutDrawData) == 16, "MeshletCutoutDrawData must match the 16-byte std430 layout");
static_assert(sizeof(MeshTaskCommand) == 12, "MeshTaskCommand must match VkDrawMeshTasksIndirectCommandEXT");
static_assert(sizeof(MeshletCullPush) == 200, "MeshletCullPush must stay within the 256-byte push-data floor");
static_assert(offsetof(MeshletCullPush, cameraPosition) == 96, "MeshletCullPush cameraPosition offset");
static_assert(offsetof(MeshletCullPush, candidates) == 112, "MeshletCullPush candidates offset");
static_assert(offsetof(MeshletCullPush, candidateCount) == 160, "MeshletCullPush candidateCount offset");
static_assert(offsetof(MeshletCullPush, cutoutMaxCommands) == 192, "MeshletCullPush cutoutMaxCommands offset");
static_assert(sizeof(MeshletMeshPush) == 112, "MeshletMeshPush must stay within the 256-byte push-data floor");
static_assert(offsetof(MeshletMeshPush, drawData) == 64, "MeshletMeshPush drawData offset");
static_assert(sizeof(MeshletCutoutPush) == 152, "MeshletCutoutPush must stay within the 256-byte push-data floor");
static_assert(offsetof(MeshletCutoutPush, cutoutDrawData) == 64, "MeshletCutoutPush cutoutDrawData offset");
static_assert(offsetof(MeshletCutoutPush, alphaCutoff) == 136, "MeshletCutoutPush alphaCutoff offset");
#endif
