// Fragment stage for the meshlet visibility pass (#34, Muyo M1). Two R32_UINT targets carry IDs rather
// than an expanded surface: target 0 is the global meshlet index (0xFFFFFFFF for background); target 1
// packs the meshlet-local triangle index in the top 8 bits and the instance index in the low 24 bits.
// The depth attachment stores the reversed-Z [0,1] value from the mesh stage's SV_Position.
//
// This stage is GLSL (not Slang) because `perprimitiveEXT in` emits the PerPrimitiveEXT interface
// decoration and MeshShadingEXT capability that Slang 2026.17 does not yet emit on a fragment input
// (slang issue #7019). The mesh stage is Slang; its primitive output location 0 is offset by its two
// vertex-output locations to location 2, matching `triangleId` here.

#version 460
#extension GL_EXT_mesh_shader : require

// Packing mirrors MESHLET_TRIANGLE_ID_SHIFT / MESHLET_INSTANCE_ID_MASK in
// shaders/shared/RenderGraph/Meshlets.h; keep the two sides in sync.
layout(location = 0) in flat uint meshletId;
layout(location = 1) in flat uint instanceId;
layout(location = 2) flat perprimitiveEXT in uint triangleId;

layout(location = 0) out uint outMeshletId;
layout(location = 1) out uint outTopology;

void main()
{
    outMeshletId = meshletId;
    outTopology = (triangleId << 24) | (instanceId & 0xFFFFFFu);
}
