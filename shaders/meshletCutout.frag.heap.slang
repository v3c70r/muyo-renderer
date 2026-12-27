// Fragment stage for the cut-out meshlet visibility node (#48). See meshletCutout.mesh.heap.slang
// for why this pipeline is Slang on both halves and how the triangle ID reaches the fragment.
//
// The alpha test is the whole point of the node: a texel below `alphaCutoff` is discarded before
// the depth test writes, so the pixel keeps the opaque or cut-out geometry behind it instead of
// falling back to the clear colour. The targets are the opaque node's: target 0 is the global
// meshlet index, target 1 packs the meshlet-local triangle ID (top 8 bits) and the instance index
// (low 24 bits), exactly as meshletVisibility.frag writes them.

#include "shared/RenderGraph/Meshlets.h"

[[vk::push_constant]]
ConstantBuffer<MeshletCutoutPush> push;

struct CutoutFragmentIn
{
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation uint meshletId : TEXCOORD0;
    [[vk::location(1)]] nointerpolation uint instanceId : TEXCOORD1;
    [[vk::location(2)]] nointerpolation uint triangleId : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD3;
};

struct CutoutFragmentOut
{
    uint meshletId : SV_Target0;
    uint topology : SV_Target1;
};

[shader("fragment")]
CutoutFragmentOut main(CutoutFragmentIn input)
{
    Texture2D<float4> alphaMask = Texture2D<float4>.Handle(push.alphaMask);
    SamplerState alphaSampler = SamplerState.Handle(push.alphaSampler);

    // glTF alphaMode MASK: discard when the texel alpha is below the cutoff (the 1-bit cut-out
    // case: 0 fails, 1 passes at a 0.5 cutoff). Sampled at LOD 0 so a 1-bit mask stays 1-bit.
    const float alpha = alphaMask.SampleLevel(alphaSampler, input.uv, 0.0).a;
    if (alpha < push.alphaCutoff)
    {
        discard;
    }

    CutoutFragmentOut output;
    output.meshletId = input.meshletId;
    output.topology = (input.triangleId << MESHLET_TRIANGLE_ID_SHIFT) | (input.instanceId & MESHLET_INSTANCE_ID_MASK);
    return output;
}
