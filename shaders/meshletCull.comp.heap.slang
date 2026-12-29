// GPU instance/meshlet culling for the renderer's phase-1 meshlet visibility path (#34, Muyo M1).
//
// One invocation per candidate (instance, meshlet) pair. The CPU builds the candidate list; this pass
// transforms each meshlet's meshoptimizer bounding sphere/normal cone by the instance transform, tests
// the camera frustum and backfacing cone, and compacts surviving meshlets into
// VkDrawMeshTasksIndirectCommandEXT entries plus a parallel draw-data array. The mesh shader reads the
// parallel record through SV_DrawIndex; the indirect command has no payload field of its own.
//
// Two streams (#48): opaque meshlets append one command each to the opaque stream; AlphaMask
// (cut-out) meshlets append to the cut-out stream, one command per MESHLET_CUTOUT_MAX_TRIANGLES
// slice of the meshlet, because the cut-out mesh shader emits unshared vertices. A dynamic meshlet
// (#49, MESHLET_RECORD_FLAG_DYNAMIC) keeps its sphere but skips the normal-cone test: its bounds
// come from the consumer and its rest-pose cone is stale.

#include "shared/RenderGraph/Meshlets.h"

[[vk::push_constant]]
ConstantBuffer<MeshletCullPush> push;

[shader("compute")]
[numthreads(256, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint candidateIndex = dispatchThreadId.x;
    if (candidateIndex >= push.candidateCount) return;

    StructuredBuffer<MeshletDrawData> candidates = StructuredBuffer<MeshletDrawData>.Handle(push.candidates);
    StructuredBuffer<MeshletInstance> instances = StructuredBuffer<MeshletInstance>.Handle(push.instances);
    StructuredBuffer<MeshletGpuRecord> meshlets = StructuredBuffer<MeshletGpuRecord>.Handle(push.meshlets);
    RWStructuredBuffer<MeshletDrawData> drawData = RWStructuredBuffer<MeshletDrawData>.Handle(push.drawData);
    RWStructuredBuffer<MeshTaskCommand> commands = RWStructuredBuffer<MeshTaskCommand>.Handle(push.commands);
    RWStructuredBuffer<uint> drawCount = RWStructuredBuffer<uint>.Handle(push.count);

    const MeshletDrawData candidate = candidates[candidateIndex];
    const MeshletGpuRecord meshlet = meshlets[candidate.meshletIndex];
    const MeshletInstance instance = instances[candidate.instanceIndex];
    const bool bDynamic = (meshlet.info.w & MESHLET_RECORD_FLAG_DYNAMIC) != 0u;

    // Bounding sphere: centre transformed as a point. The radius bound has to hold for every affine
    // transform the consumer can supply, not just rotations:
    // - orthogonal columns (rotation/reflection with any per-axis scale) have singular values equal to the
    //   column lengths, so the largest column length is exact;
    // - a shear can have a larger spectral norm than any column length, so use the Frobenius norm, which
    //   upper-bounds the spectral norm for every matrix.
    const float3 worldCenter = mul(instance.world, float4(meshlet.sphere.xyz, 1.0)).xyz;
    const float3 column0 = mul(instance.world, float4(1.0, 0.0, 0.0, 0.0)).xyz;
    const float3 column1 = mul(instance.world, float4(0.0, 1.0, 0.0, 0.0)).xyz;
    const float3 column2 = mul(instance.world, float4(0.0, 0.0, 1.0, 0.0)).xyz;
    const float length0 = length(column0);
    const float length1 = length(column1);
    const float length2 = length(column2);
    const float kTransformTolerance = 1e-4;
    const bool bOrthogonal = abs(dot(column0, column1)) <= kTransformTolerance * length0 * length1 &&
                             abs(dot(column0, column2)) <= kTransformTolerance * length0 * length2 &&
                             abs(dot(column1, column2)) <= kTransformTolerance * length1 * length2;
    const float maxLength = max(length0, max(length1, length2));
    const float radiusScale =
        bOrthogonal ? maxLength : sqrt(length0 * length0 + length1 * length1 + length2 * length2);
    const float worldRadius = meshlet.sphere.w * radiusScale;

    bool bVisible = true;
    for (uint planeIndex = 0; planeIndex < 6; ++planeIndex)
    {
        const float4 plane = push.frustumPlanes[planeIndex];
        if (dot(plane.xyz, worldCenter) + plane.w < -worldRadius)
        {
            bVisible = false;
            break;
        }
    }

    // Normal-cone backface cull. Double-sided materials cannot be culled by facing; the package's
    // MeshFlag::DoubleSided bit is the authority. The perspective formula is the one documented by
    // meshoptimizer: reject when dot(normalize(apex - camera), axis) >= cutoff.
    //
    // The cone bound is only preserved by a similarity transform (orthogonal columns of equal length,
    // including a uniform reflection). Non-uniform scale and shear can widen the normal cone, so we skip
    // the cone test for those transforms and stay conservative. For a similarity we transform the
    // geometric normal with the adjugate (det(M) * M^-T), which also handles reflection: the geometric
    // normal of a reflected triangle flips by sign(det M), while the plane-cone apex transforms as a point.
    const bool bSimilarity = bOrthogonal && length0 > 0.0 && abs(length0 - length1) <= kTransformTolerance * maxLength &&
                             abs(length0 - length2) <= kTransformTolerance * maxLength;
    if (bVisible && !bDynamic && (meshlet.info.z & MESHLET_FLAG_DOUBLE_SIDED) == 0 && bSimilarity)
    {
        const float3 localAxis = meshlet.coneAxis.xyz;
        float3 worldAxis = cross(column1, column2) * localAxis.x + cross(column2, column0) * localAxis.y +
                           cross(column0, column1) * localAxis.z;
        const float axisLength = length(worldAxis);
        if (axisLength > 0.0)
        {
            worldAxis /= axisLength;
            const float3 worldApex = mul(instance.world, float4(meshlet.coneApex.xyz, 1.0)).xyz;
            float3 toApex = worldApex - push.cameraPosition.xyz;
            const float apexDistance = length(toApex);
            if (apexDistance > 0.0)
            {
                toApex /= apexDistance;
                if (dot(toApex, worldAxis) >= meshlet.coneApex.w) bVisible = false;
            }
        }
    }

    if (!bVisible) return;

    if ((meshlet.info.z & MESHLET_FLAG_ALPHA_MASK) != 0u)
    {
        // Cut-out stream. The pass sizes it to one command per slice of every AlphaMask candidate,
        // so the atomic count cannot exceed cutoutMaxCommands; the guard keeps a future
        // decoupled capacity honest.
        if (push.cutoutMaxCommands == 0u) return;
        RWStructuredBuffer<MeshTaskCommand> cutoutCommands =
            RWStructuredBuffer<MeshTaskCommand>.Handle(push.cutoutCommands);
        RWStructuredBuffer<uint> cutoutCount = RWStructuredBuffer<uint>.Handle(push.cutoutCount);
        RWStructuredBuffer<MeshletCutoutDrawData> cutoutDrawData =
            RWStructuredBuffer<MeshletCutoutDrawData>.Handle(push.cutoutDrawData);

        const uint sliceCount = (meshlet.range.w + MESHLET_CUTOUT_MAX_TRIANGLES - 1u) / MESHLET_CUTOUT_MAX_TRIANGLES;
        uint slot = 0;
        InterlockedAdd(cutoutCount[0], sliceCount, slot);
        if (slot + sliceCount > push.cutoutMaxCommands) return;

        MeshTaskCommand command;
        command.groupCountX = 1;
        command.groupCountY = 1;
        command.groupCountZ = 1;
        for (uint slice = 0; slice < sliceCount; ++slice)
        {
            MeshletCutoutDrawData data;
            data.meshletIndex = candidate.meshletIndex;
            data.instanceIndex = candidate.instanceIndex;
            data.triangleBase = slice * MESHLET_CUTOUT_MAX_TRIANGLES;
            data.materialIndex = candidate.materialIndex;
            cutoutCommands[slot + slice] = command;
            cutoutDrawData[slot + slice] = data;
        }
        return;
    }

    uint slot = 0;
    InterlockedAdd(drawCount[0], 1, slot);
    // MeshletVisibilityPass sizes commands/count to candidateCount, so there is at most one append per
    // candidate and the atomic count cannot exceed maxCommands. A future decoupled capacity must clamp
    // the count to maxCommands here before the indirect draw consumes it.
    if (slot >= push.maxCommands) return;

    MeshTaskCommand command;
    command.groupCountX = 1;
    command.groupCountY = 1;
    command.groupCountZ = 1;
    commands[slot] = command;
    drawData[slot] = candidate;
}
