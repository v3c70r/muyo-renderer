// Meshlet visibility debug resolve (#34, phase 1). Reads the R32_UINT meshlet/topology targets and the
// D32 reversed-Z depth through heap sampled-image descriptors (OpImageFetch, no sampler) and writes a
// deterministic palette so coverage, meshlet boundaries and triangle/instance ids are visible.

#include "shared/RenderGraph/Meshlets.h"

struct Push
{
    uint2 meshletIds;
    uint2 topology;
    uint2 depth;
    float2 extent;
};

[[vk::push_constant]]
ConstantBuffer<Push> push;

[shader("fragment")]
float4 main(float2 uv : TEXCOORD0) : SV_Target
{
    const int2 pixel = clamp(int2(uv * push.extent), int2(0), int2(push.extent) - 1);
    const uint meshletId = Texture2D<uint>.Handle(push.meshletIds).Load(int3(pixel, 0));
    const uint topology = Texture2D<uint>.Handle(push.topology).Load(int3(pixel, 0));
    const float depth = Texture2D<float>.Handle(push.depth).Load(int3(pixel, 0));

    if (meshletId == MESHLET_VISIBILITY_BACKGROUND)
    {
        return float4(0.035, 0.04, 0.055, 1.0);
    }

    const uint instanceId = topology & MESHLET_INSTANCE_ID_MASK;
    const uint triangleId = topology >> MESHLET_TRIANGLE_ID_SHIFT;
    uint hash = meshletId * 2654435761u;
    hash ^= instanceId * 40503u;
    hash ^= triangleId * 2246822519u;
    hash ^= hash >> 15;
    float3 color = float3(float(hash & 255u), float((hash >> 8) & 255u), float((hash >> 16) & 255u)) / 255.0;
    color = 0.25 + 0.75 * color;

    // Reversed-Z: near is 1, far is 0. Fade distant geometry so depth/overlap is readable.
    const float shade = 0.35 + 0.65 * saturate(depth);
    return float4(color * shade, 1.0);
}
