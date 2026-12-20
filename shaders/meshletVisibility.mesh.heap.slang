// Mesh-shader visibility pass for renderer GPU-driven meshlet geometry (#34, Muyo M1).
//
// One workgroup emits one meshlet (64 vertices / 126 triangles, the offline package default profile).
// The draw's SV_DrawIndex indexes the parallel MeshletDrawData array written by meshletCull: the
// indirect VkDrawMeshTasksIndirectCommandEXT has no payload field. Vertices are fetched through the
// heap storage buffers and transformed by the instance world matrix and reversed-Z view-projection;
// the fragment stage writes meshlet/instance/triangle IDs into two R32_UINT targets. The triangle ID is
// a per-primitive output: Slang 2026.17 emits PerPrimitiveEXT on this stage but not on a Slang fragment
// input (slang issue #7019), so the fragment half is a small GLSL module whose `perprimitiveEXT in`
// emits the matching decoration. The explicit primitive location is 0 and Slang offsets it by the two
// vertex-output locations, placing it at location 2 to match the GLSL fragment input.

#include "shared/RenderGraph/Meshlets.h"

[[vk::push_constant]]
ConstantBuffer<MeshletMeshPush> push;

struct VisibilityVertexOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation uint meshletId : TEXCOORD0;
    [[vk::location(1)]] nointerpolation uint instanceId : TEXCOORD1;
};

struct VisibilityPrimitiveOut
{
    [[vk::location(0)]] nointerpolation uint triangleId : TEXCOORD2;
};

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(32, 1, 1)]
void main(uint3 groupThreadId : SV_GroupThreadID, uint drawIndex : SV_DrawIndex,
          OutputVertices<VisibilityVertexOut, MESHLET_MAX_VERTICES> vertices,
          OutputIndices<uint3, MESHLET_MAX_TRIANGLES> triangles,
          OutputPrimitives<VisibilityPrimitiveOut, MESHLET_MAX_TRIANGLES> primitives)
{
    StructuredBuffer<MeshletDrawData> drawData = StructuredBuffer<MeshletDrawData>.Handle(push.drawData);
    StructuredBuffer<MeshletInstance> instances = StructuredBuffer<MeshletInstance>.Handle(push.instances);
    StructuredBuffer<MeshletGpuRecord> meshlets = StructuredBuffer<MeshletGpuRecord>.Handle(push.meshlets);
    StructuredBuffer<uint> meshletVertexIndices = StructuredBuffer<uint>.Handle(push.meshletVertexIndices);
    StructuredBuffer<uint> meshletTriangles = StructuredBuffer<uint>.Handle(push.meshletTriangles);
    StructuredBuffer<float4> positions = StructuredBuffer<float4>.Handle(push.positions);

    const MeshletDrawData draw = drawData[drawIndex];
    const MeshletGpuRecord meshlet = meshlets[draw.meshletIndex];
    const MeshletInstance instance = instances[draw.instanceIndex];

    SetMeshOutputCounts(meshlet.range.z, meshlet.range.w);

    for (uint vertex = groupThreadId.x; vertex < meshlet.range.z; vertex += 32)
    {
        const uint globalVertex = meshletVertexIndices[meshlet.range.x + vertex];
        const float4 localPosition = positions[globalVertex];
        const float4 worldPosition = mul(instance.world, float4(localPosition.xyz, 1.0));
        VisibilityVertexOut output;
        output.position = mul(push.viewProj, worldPosition);
        output.meshletId = draw.meshletIndex;
        output.instanceId = draw.instanceIndex;
        vertices[vertex] = output;
    }

    for (uint triangle = groupThreadId.x; triangle < meshlet.range.w; triangle += 32)
    {
        const uint packed = meshletTriangles[meshlet.range.y + triangle];
        triangles[triangle] = uint3(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu);
        VisibilityPrimitiveOut output;
        output.triangleId = triangle;
        primitives[triangle] = output;
    }
}
