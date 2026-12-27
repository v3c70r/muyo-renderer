// Cut-out mesh stage for the meshlet visibility pass (#48).
//
// AlphaMask meshlets are rasterised by this second pipeline after the opaque one, into the same
// visibility targets and depth. The fragment stage samples the alpha mask and discards failed texels
// *before* the depth test writes, so a cut-out texel leaves the opaque or cut-out geometry behind
// it in place (the wgpu alpha-tested-prepass semantics, in one pass, with no layer count limit).
//
// The fragment half is Slang, not the GLSL module the opaque path uses, because it has to sample a
// heap descriptor. Slang 2026.17 does not emit PerPrimitiveEXT on a fragment input (slang #7019),
// so the flat triangle ID travels as a vertex attribute instead: every triangle emits its own three
// vertices (MESHLET_CUTOUT_MAX_VERTICES = 3 * MESHLET_CUTOUT_MAX_TRIANGLES), one thread per triangle.

#include "shared/RenderGraph/Meshlets.h"

[[vk::push_constant]]
ConstantBuffer<MeshletCutoutPush> push;

struct CutoutVertexOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation uint meshletId : TEXCOORD0;
    [[vk::location(1)]] nointerpolation uint instanceId : TEXCOORD1;
    [[vk::location(2)]] nointerpolation uint triangleId : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD3;
};

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(MESHLET_CUTOUT_MAX_TRIANGLES, 1, 1)]
void main(uint3 groupThreadId : SV_GroupThreadID, uint drawIndex : SV_DrawIndex,
          OutputVertices<CutoutVertexOut, MESHLET_CUTOUT_MAX_VERTICES> vertices,
          OutputIndices<uint3, MESHLET_CUTOUT_MAX_TRIANGLES> triangles)
{
    StructuredBuffer<MeshletCutoutDrawData> drawData = StructuredBuffer<MeshletCutoutDrawData>.Handle(
        push.cutoutDrawData);
    StructuredBuffer<MeshletInstance> instances = StructuredBuffer<MeshletInstance>.Handle(push.instances);
    StructuredBuffer<MeshletGpuRecord> meshlets = StructuredBuffer<MeshletGpuRecord>.Handle(push.meshlets);
    StructuredBuffer<uint> meshletVertexIndices = StructuredBuffer<uint>.Handle(push.meshletVertexIndices);
    StructuredBuffer<uint> meshletTriangles = StructuredBuffer<uint>.Handle(push.meshletTriangles);
    StructuredBuffer<float4> positions = StructuredBuffer<float4>.Handle(push.positions);
    StructuredBuffer<float2> uvs = StructuredBuffer<float2>.Handle(push.uvs);

    const MeshletCutoutDrawData draw = drawData[drawIndex];
    const MeshletGpuRecord meshlet = meshlets[draw.meshletIndex];
    const MeshletInstance instance = instances[draw.instanceIndex];

    // One slice of the meshlet; the cull emitted one command per slice and the last one may be short.
    const uint triangleCount = min(MESHLET_CUTOUT_MAX_TRIANGLES, meshlet.range.w - draw.triangleBase);
    SetMeshOutputCounts(triangleCount * 3u, triangleCount);

    const uint triangle = groupThreadId.x;
    if (triangle >= triangleCount) return;

    const uint packed = meshletTriangles[meshlet.range.y + draw.triangleBase + triangle];
    const uint3 local = uint3(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu);
    for (uint corner = 0; corner < 3; ++corner)
    {
        const uint localVertex = corner == 0u ? local.x : (corner == 1u ? local.y : local.z);
        const uint globalVertex = meshletVertexIndices[meshlet.range.x + localVertex];
        const float4 localPosition = positions[globalVertex];
        const float4 worldPosition = mul(instance.world, float4(localPosition.xyz, 1.0));
        CutoutVertexOut output;
        output.position = mul(push.viewProj, worldPosition);
        output.meshletId = draw.meshletIndex;
        output.instanceId = draw.instanceIndex;
        output.triangleId = draw.triangleBase + triangle;
        output.uv = uvs[globalVertex];
        vertices[triangle * 3u + corner] = output;
    }
    triangles[triangle] = uint3(triangle * 3u, triangle * 3u + 1u, triangle * 3u + 2u);
}
