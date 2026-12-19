# Muyo library requirements: renderer blockers and AAA gaps

**Status:** revised 2026-12-18, checked against Muyo `d636ee7` and `muyo-renderer` `7c1be21`. The requirements
are proposals: no Muyo source change has landed. The 2026-12-18 pass updated the three planning documents in
the working tree and created the tracking issues on `v3c70r/Muyo` and `v3c70r/muyo-renderer`; see
[Tracking (2026-12-18)](#tracking-2026-12-18) below.
No feature has landed on `main` (`7c1be21`); as of 2026-12-18 the renderer working tree contains in-progress
work (meshlet compiler/package, asset fetch, and texture/mip/importer changes). A 2026-12-18 evening snapshot of
that tree was rebuilt and tested on RDNA4 (system Mesa 26.3.2) in Debug and Release: default 141 cases (140
passed, 1 skipped)/39851 assertions, RT 147 cases (142 passed, 5 skipped)/39863 assertions each; it is still
uncommitted.
**Companion documents:** [GPU-Driven-Renderer-Plan.md](GPU-Driven-Renderer-Plan.md) is the renderer plan;
[Muyo-Requirements-Feasibility.md](Muyo-Requirements-Feasibility.md) is the feasibility assessment and evidence
base. Together the three documents supersede the 2026-12-17 assumptions (RDNA3 review-only, RDNA4 absent,
Windows treated as excluded, NVIDIA on the critical path, clay-only first delivery).
**Hardware matrix (2026-12-18):** Linux/RADV on **RDNA2** (`qgu-z13`, Radeon 680M), **RDNA3**
(`qgu-mini-builder`, Radeon 740M) and **RDNA4** (`qgu-big-brain`, 2× Radeon AI PRO R9700, GPU0 only). RDNA4
GPU0 is the preferred **performance** host; RDNA2 and RDNA3 are correctness/validation rows. **Windows** is
untested pending AMD Windows driver capability (not permanently unsupported); **NVIDIA** is relaxed and
outside current acceptance; **AMDVLK** is excluded by the heap floor; **RDNA3.5** has no hardware. RDNA2 and
RDNA3 run RADV / Mesa 26.3.1; RDNA4 runs system RADV / Mesa 26.3.2 (upgraded 2026-12-18 evening); all three
are Vulkan 1.4.363 with SDK/loader/validation 1.4.363. The measured rows and the issue map are recorded in the
feasibility report and plan; RDNA4's working-tree rebuild/test pass is in #408.

Muyo's scope stays the device and render graph. Meshlet preprocessing, cluster LOD, culling data and algorithms,
GPU command generation, material graphs, lighting, GI, denoisers, scene import, resource streaming, animation,
and frame pacing stay in `muyo-renderer`. The list below is only where Muyo's API, dependencies or device policy
force the renderer's shape, or where the library's own layer is still below AAA standard.

Priorities:

- **P0** blocks the first GPU-driven geometry delivery or the performance evidence that must accompany it.
- **P1** blocks the RT/GI and material phases of the renderer plan.
- **P2** is required for an AAA-grade library layer (platform reach, CPU scale, pipeline generality), but does
  not block the first renderer slices.

| ID | Priority | Requirement | Blocks | Existing issues |
| --- | --- | --- | --- | --- |
| M1 | P0 | Mesh-shader graphics pipelines through the graph | First GPU-driven geometry pass | [#397](https://github.com/v3c70r/Muyo/issues/397) (new; #265 closed history) |
| M2 | P0 | GPU timestamp queries and real per-node timing | Benchmark protocol, trace, regression work | [#197](https://github.com/v3c70r/Muyo/issues/197) (extended) |
| G1 | P0 | Per-attachment depth/stencil clear values for reversed-Z | Two-phase Hi-Z and the geometry acceptance | [#406](https://github.com/v3c70r/Muyo/issues/406) (new) |
| M3 | P1 (conditional, NVIDIA-only) | RADV heap structured-buffer probe and documented NVIDIA divergence | GPU culling and material data on RTX 30 — outside current acceptance | [#407](https://github.com/v3c70r/Muyo/issues/407) (reduced); [#233](https://github.com/v3c70r/Muyo/issues/233), [#262](https://github.com/v3c70r/Muyo/issues/262) stay open |
| M4 | P1 | Runtime ray-query capability and feature tiers | RT shadows and GI | [#398](https://github.com/v3c70r/Muyo/issues/398) (new); [#287](https://github.com/v3c70r/Muyo/issues/287) |
| M5 | P1 | Acceleration-structure representation and RT correctness on RADV | Any ray-traced effect | [#399](https://github.com/v3c70r/Muyo/issues/399) (new); [#223](https://github.com/v3c70r/Muyo/issues/223), [#238](https://github.com/v3c70r/Muyo/issues/238), renderer [#18](https://github.com/v3c70r/muyo-renderer/issues/18) stay open; [#19](https://github.com/v3c70r/Muyo/issues/19) related |
| M6 | P1 minimal / P2 full | Acceleration-structure ownership and build integration | Large dynamic RT scenes, AS lifetime | [#400](https://github.com/v3c70r/Muyo/issues/400) (new) |
| M7 | P1 | MSAA images and resolves | Hair, alpha-to-coverage, geometric AA | [#144](https://github.com/v3c70r/Muyo/issues/144) (extended; raised to P1 Graph parity) |
| M8 | P1 | Optional 8-bit and integer-dot-product feature tiers | FSR/XeSS-class upscaling, quantized workloads | [#80](https://github.com/v3c70r/Muyo/issues/80) (extended) |
| M9 | P2 (decision) | Documented binding matrix and heap-floor decision for devices without `VK_EXT_descriptor_heap` | Windows RDNA2 pending AMD driver capability, wider AAA reach | [#401](https://github.com/v3c70r/Muyo/issues/401) (new); [#408](https://github.com/v3c70r/Muyo/issues/408) |
| M10a | P2 | Threading contract, thread-safe caches/pools and multi-builder rules | CPU scalability on AAA-size frames | [#402](https://github.com/v3c70r/Muyo/issues/402) (new) |
| M10b | P2 | Opt-in parallel command recording with deterministic plans | CPU scalability on AAA-size frames | [#402](https://github.com/v3c70r/Muyo/issues/402) (new) |
| M11 | P2 | Transfer-capable upload/readback queue and topology | Streaming and upload overlap | [#403](https://github.com/v3c70r/Muyo/issues/403) (new) |
| M12a | P1 | Image barrier and view correctness fix (baseline subresource handling) | KTX2/mip textures in the first delivery | [#404](https://github.com/v3c70r/Muyo/issues/404) (new; debt: fix early) |
| M12b | P2 | Optional per-use subresource ranges, views and hazard tracking | Mip/layer streaming, partial transitions | [#404](https://github.com/v3c70r/Muyo/issues/404) (new) |
| M13 | P2 | Complete dynamic pipeline state and generic vertex input (M13a earlier for compositing) | Pipeline generality and PSO count | [#405](https://github.com/v3c70r/Muyo/issues/405) (new) |

## Additional gaps found in the audit (G1–G3)

Three gaps in the current tree were not in the original list. G1 is a tracked P0 requirement (#406); G2 and G3
are contract/test notes for the renderer plan and appear where they affect a requirement.

| ID | Priority | Gap | Tracking |
| --- | --- | --- | --- |
| G1 | P0 | Per-attachment depth/stencil clear values; depth clear is hard-coded to `1.0f`, blocking reversed-Z | [#406](https://github.com/v3c70r/Muyo/issues/406) |
| G2 | Plan contract | Persistent graph-owned resources are rejected at `inFlightCount > 1`; use imported per-slot resources or in-flight = 1 | Documented contract; see M6 and renderer plan §4.2 |
| G3 | Test coverage | D32 sampling is declared by the renderer path but not exercised by a test | Add with the first depth-consuming pass (phase 1) |

### G1. Per-attachment depth clear values for reversed-Z

**Evidence.** `BeginRendering` clears depth attachments with `{1.0f, 0}`
([`RenderGraphBuilder.cpp`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/RenderGraphBuilder.cpp), lines 3100–3102);
colour clears come from the node's `attachmentClearValues`, and depth/stencil clears are not declarable.
The plan requires 32-bit reversed-Z depth (clear `0.0`); `CompareOp::GREATER` already exists, so this is the
missing piece for two-phase Hi-Z and the visibility depth target. Depth and stencil clear values must be
per-attachment, like colour clears.

**Required.** Add per-attachment depth and stencil clear values to the node declaration/PSO path, use them in
`BeginRendering`, validate the added state (depth/stencil attachment presence, range where applicable), and
keep `1.0f` as the default for existing nodes. Add a graph test covering a reversed-Z clear and the default.

**Done when.** A graph node declares a `0.0` depth clear for a reversed-Z target and the rendered depth uses
it, with no validation errors; existing nodes keep the `1.0f` default; the test fails on the current tree.
This is 1–2 days and should land before phase-1 Hi-Z work.

### G2. Persistent graph-owned resources at `inFlightCount > 1`

The graph rejects persistent graph-owned resources at `inFlightCount > 1` by name
([`RenderGraphBuilder.cpp`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/RenderGraphBuilder.cpp), lines 2942–2959).
That is a documented contract, not necessarily a bug: the renderer can use imported per-execution resources
re-pointed per slot, or run with in-flight = 1. Phase-1 history buffers (Hi-Z history, persistent visibility
state) and the benchmark must state which pattern they use. If imported per-slot resources are used, the
re-pointing contract (#83) must be tested. Full graph-owned persistent AS is the same constraint (M6).

### G3. D32 sampling coverage test

Depth sampling is declared by the existing renderer path but not exercised by a test. Add a test once the first
depth-consuming pass exists (phase 1); no new Muyo API is needed. Cover the barrier and view path for sampling
a depth image written in an earlier node.

## P0 — blocks the first delivery

The P0 requirements are M1, M2 and G1 (G1 is detailed in the Additional gaps section above).

### M1. Mesh-shader graphics pipelines through the graph

**Evidence.** A graph graphics node is created with a hard-coded vertex + fragment pair. Graphics pipeline
creation in [`RenderGraphBuilder.cpp`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/RenderGraphBuilder.cpp) is at line
1808 in `d636ee7` (not ~1830) and calls `CreatePipelineFromPSODesc` in
[`PSODesc.h`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/PSODesc.h), which routes through
`PipelineStateBuilder::setShaderModules`; that function rejects anything other than exactly two modules
([`PipelineStateBuilder.cpp`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderDevice/PipelineStateBuilder.cpp), around line 85).
`ValidateNodeShape` only counts shaders. A mesh + fragment pair therefore **fails at pipeline creation**
(`vkCreateGraphicsPipelines`/validation, as a stage/execution-model mismatch): the two modules are assigned
`VERTEX`/`FRAGMENT`, and a three-module task + mesh + fragment set is rejected by the count check. It is not
silently built as vertex + fragment. The app at `7c1be21` requests no mesh extension.

Several pieces already exist: `DRAW_COMMAND_BUFFER`/`INDIRECT_BUFFER` roles and their compute-write →
`DRAW_INDIRECT` read policies, mesh/task stage bits in `SAMPLED` barriers and trace names,
`RecordEnabledStages` reacting to a caller mesh feature chain, the `vkCmdDrawMeshTasksEXT` loader, and
`shaderDrawParameters`/`drawIndirectCount`. Missing are a runtime capability query/verification, a stage-aware
`PSODesc`/no-vertex-input path, reflection-derived stage sets, the stage layout in the pipeline cache key, and
the indirect / indirect-count command loaders. **Shader compilation and reflection are not the gap:** SDK Slang
2026.17 compiles `[shader("mesh")]` and `SV_DrawIndex` with the heap capabilities, and SPIRV-Reflect already
reports the mesh stage. Shader compilation rules stay in the renderer; they are not a Muyo requirement.

**Required.**

- Request and verify `VK_EXT_mesh_shader` (`meshShader`; `taskShader` optional and off by default), with a
  runtime capability answer rather than a compile-time promise, and a named Build error when a mesh node is
  used without the feature.
- Stage-aware shader handling and pipeline creation: mesh + fragment, optionally task + mesh + fragment. Mesh
  pipelines must be created without vertex input / input assembly; pipeline cache keys must include the stage
  layout.
- Graph node shape and validation derived from reflected shader stages instead of a hard-coded two-module
  pairing, or explicit stage declarations verified against reflection. The node should remain the owner of
  its pipeline so the graph's cache and barriers stay coherent.
- Load and expose `vkCmdDrawMeshTasksIndirectEXT` and `vkCmdDrawMeshTasksIndirectCountEXT`. A count buffer
  written by a culling compute node and read by the mesh node must get the right command-buffer roles,
  barriers and pipeline stage masks; the existing `DRAW_COMMAND_BUFFER`/`INDIRECT_BUFFER` roles cover most of
  this and need tests on the actual path.
- A stage-aware `PSODesc` path that does not require a vertex layout for a mesh node.

**Done when.** A renderer graph node uses a mesh + fragment descriptor-heap pipeline with no vertex buffer,
consumes a GPU-written indirect count buffer, draws through `vkCmdDrawMeshTasksIndirectCountEXT`, is
validation clean, and is reused across `Build()` calls. Tests cover stage selection and the pipeline cache;
hardware runs cover **RADV RDNA2, RDNA3 and RDNA4** (all three expose mesh/task shaders, 256 output
vertices/primitives and 32 KiB output memory; `meshShaderQueries=false`). Task shaders are not required for
this acceptance and no RTX row gates it. No mesh draw has been executed on these rows yet: the evidence is
capability, the renderer shader corpus compiling through the SDK, and reflection.

**Issue:** [#397](https://github.com/v3c70r/Muyo/issues/397) — "RenderGraph: mesh-shader graphics pipelines
through the graph (mesh + fragment, optional task)".

### M2. GPU timestamp queries and real per-node timing

**Evidence.** [`RenderGraphTrace.h`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/RenderGraphTrace.h) defines GPU
interval and timestamp-scope fields, but they are reserved; `RenderGraphBuilder.cpp` sets `bKnown` false and
never writes a timestamp. Muyo has no query-pool API and no `vkCmdWriteTimestamp2`. This requirement is the
**timing half of #197**; the issue's occupancy, bubbles, critical path, duration timeline and Tracy backend are
separate. Three additional gaps surfaced in the audit: `TraceNode` has no GPU interval field at all, there is
no whole-queue interval field, and `SetTraceSink` fires at submission rather than completion, so asynchronous
readback needs a separate opt-in timing result/sink. `timestampValidBits`, `timestampPeriod` and
`timestampComputeAndGraphics` are read from the physical device and discarded.

**Required.**

- A query-pool API on the device (timestamp queries at minimum; pipeline-statistics queries are useful but not
  required for the first delivery) with create/destroy/reset/write/read and availability handling. Use
  `VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT`, with no `WAIT_BIT` in the steady state.
- Graph-managed timestamp queries per execution slot, recorded around node or segment boundaries and reset
  outside render passes after the prior execution completed and was read. Results must be readable
  asynchronously after the execution's timeline completes: no `vkQueueWaitIdle` in the steady-state benchmark
  loop.
- Populate the trace's GPU intervals and timestamp scope from the real query state: per-node and whole-queue
  intervals, queue-family timestamp validity bits, period, shared clock domain, and calibration state. Do not
  sum intervals from different clock domains and present the result as a frame time; `timestampComputeAndGraphics`
  is not by itself a cross-queue comparability proof.
- Preserve the synchronous structural trace when timing is off; deliver async timings in execution order
  through an explicit opt-in sink/result. `TraceInterval::valid` is false, not zero, when a queue cannot
  timestamp or timing is off; `capabilities.timings` becomes true only after actual readback.
- Make timing opt-in or cheap enough to leave enabled in diagnostic captures.

**Done when.** A trace names valid GPU begin/end times for graph nodes and whole queues with no validation
errors. The application can read one execution's timings after a timeline wait (`inFlightCount=2`) while later
work is in flight, without a queue wait in the steady state. Dedicated-compute and single-family-topology
cases are both covered. `TraceInterval::valid` is false, not zero, when a queue cannot timestamp. Hardware
rows: **RADV RDNA2, RDNA3 and RDNA4**; all three have 64 valid timestamp bits on graphics and compute families
(RDNA2 period 10 ns; RDNA3 10.019 ns with families 0–3 at 64 bits and sparse family 4 at 0; RDNA4 10 ns with
families 0–3 at 64 bits and sparse family 4 at 0), calibrated-timestamp extensions and host query reset.

**Issue:** [#197](https://github.com/v3c70r/Muyo/issues/197) — extended with "per-node timestamp collection
and an asynchronous query API" (label `api-change` added).

## P1 — RT/GI and materials

M3 is listed here for numeric order; it is conditional and NVIDIA-only, outside the current RADV acceptance
matrix. M4–M8 are the RT/GI and material prerequisites. M12a is scheduled at P1 (it precedes KTX2/mip
textures) and is detailed with M12 under P2.

### M3. Heap structured-data reads on NVIDIA (conditional, NVIDIA-only)

**Evidence.** #262 documents descriptor-heap `StructuredBuffer` reads of array-typed struct members returning
garbage on RTX 3090 (driver 595.99.02) while the SPIR-V is well formed and RADV reads correctly; the GBUFFER
path was flattened to work around it. #233's non-zero-offset drop is **suspected**, not confirmed: the
confirmed part is NVIDIA value-dependent divergence (3.6/4.0/4.5/5.8) while RADV is monotonic and GPU-AV
reports no invalid access. The GPU frustum-culling shader still reads `PerObjData::vAABBMin`/`vAABBMax` with
`TODO(#262)`. NVIDIA is relaxed and outside current acceptance, so the root cause is not reproducible from
Muyo source; #233 and #262 stay open for later driver work, and the flattening workaround stays until then.
RADV RDNA2/RDNA3/RDNA4 read the existing probes correctly, but those probes are indirect (visible counts and
colour checks, not byte-exact heap readback).

**Required.**

- Add byte-exact heap `StructuredBuffer` probes: nested array members at a non-zero offset, scalar/vector
  members at offsets 16/24/64/320, and index > 0, compared against uploaded bytes; compile with the pinned
  Slang heap rules and run on RADV RDNA2/RDNA3/RDNA4.
- Keep the flattening workaround with a removal issue; do not define a permanent "no arrays in shader
  structs" contract.
- Record the NVIDIA limitation with driver/Slang version range and workarounds; reopen the root-cause work
  only if NVIDIA rows return to the matrix. Do not adopt an NVIDIA row as a release gate now.

**Done when.** The byte-exact probe passes on RADV RDNA2/RDNA3/RDNA4 and llvmpipe where heap is available;
the NVIDIA limitation is recorded with versions and workarounds; #233/#262 remain open; RTX 30 is no longer in
this requirement's done-when. Reduced effort is 2–4 days.

**Issue:** [#407](https://github.com/v3c70r/Muyo/issues/407) — "Descriptors: RADV heap structured-buffer probe
and documented NVIDIA divergence" (reduced form; [#233](https://github.com/v3c70r/Muyo/issues/233) and
[#262](https://github.com/v3c70r/Muyo/issues/262) remain open).

### M4. Ray query as a runtime capability, with feature tiers

**Evidence.** `VkRenderDevice::IsRayTracingSupported()` is a compile-time `FEATURE_RAY_TRACING` answer, while
the application must add the RT-pipeline extension and feature structs itself. Ray query is not part of the
device's capability policy or tests, and there is no runtime capability report. The device layer owns the
Vulkan 1.1/1.2/1.3 feature structs (VUIDs `pNext-02830`/`pNext-06532` forbid a consumer adding the standalone
8-bit/dot-product structs alongside them), so a consumer cannot enable promoted features — the same ownership
problem as #80. `FEATURE_RAY_TRACING` also gates the allocator's SBT/BVH pools (that is #287), and ray query
has no path at all.

Audit additions: caller-passed extension feature structs are **not verified** against the physical device
(only the device's own requirements are; duplicate structs are not detected, and `RecordEnabledStages` rewrites
`pNext` in place). Ray query's dependencies are `VK_KHR_acceleration_structure` + `accelerationStructure`,
`VK_KHR_deferred_host_operations`, and SPIR-V 1.4, with `shaderInt64`/BDA already in the floor. The
`ACCEL_STRUCTURE` READ barrier stage is hard-coded to `RAY_TRACING_SHADER_BIT_KHR`
(`ResourceUseResolver.h:172`): it throws with ray-query-only, and with RT pipeline on a compute ray-query node
gets the wrong stage (VUIDs 03927/06256). 16-bit **storage and F16 arithmetic** are already required;
`shaderInt16` is not. Cooperative-matrix property enumeration must stay lazy (#72).

**Required.**

- Add `VK_KHR_ray_query` with its feature (`rayQuery`) and a runtime capability query, separate from the RT
  pipeline capability. Compute ray-query nodes should not require `FEATURE_RAY_TRACING` or an RT pipeline.
- Introduce a capability-tier model: the device reports which optional features are supported and enabled, and
  the graph uses those answers for validation and stage masks. At minimum: mesh shader, ray query, RT pipeline,
  16-bit storage/F16 arithmetic, 8-bit/dot product (M8), cooperative matrix, and later compute derivatives and
  64-bit atomics.
- Verify every caller-passed extension feature the graph relies on; reject duplicates or unsupported requests
  by name.
- Make the AS-read and AS-build pipeline stages queue- and tier-aware (compute for ray query, RT for trace;
  the AS build stage enabled when building), so M4 and M5 close together.
- Retire compile-time `FEATURE_RAY_TRACING` gating as a consumer gate; fix #287 (allocator RT pools are a
  validation failure on non-RT devices and are not NVIDIA-specific). Keep the required heap floor gated by
  M9's decision rather than folding it into this tier.

**Done when.** A device can be created with ray query enabled and the RT pipeline either present or absent
from a runtime choice; a compute ray query runs in a graph compute node and reports its capability without a
compile flag changing the code path. Unsupported devices are reported, not undefined; unverified or duplicate
caller chains are rejected by name; `FEATURE_RAY_TRACING` no longer decides whether a consumer can use ray
queries; #287 is fixed and a ray-query-only configuration is validation clean. Hardware rows: **RADV RDNA2,
RDNA3 and RDNA4** (all three support ray query, RT pipeline, AS, 8-bit/dot-product, F16/I16, image-int64
atomics; cooperative matrix is absent on RDNA2, present on RDNA3 with 14 sets and RDNA4 with 20 sets, both
compute-only, and stays optional and separate).

**Issue:** [#398](https://github.com/v3c70r/Muyo/issues/398) — "Device: runtime ray-query capability and
optional feature tiers"; [#287](https://github.com/v3c70r/Muyo/issues/287) (raised to P1 Graph parity).

### M5. Acceleration-structure representation and RT correctness on RADV

**Evidence.** On all three RADV rows the acceleration-structure descriptor is **16 bytes**, while Slang's
descriptor-heap `.Handle` lowering uses an 8-byte `ArrayStride` for AS entries. The direct heap AS path is
rejected on RADV, and a compute AS-use node would be silently mismatched because only `RAY_TRACING` nodes are
guarded. On RTX 3090 the direct AS path produces zero hits and hangs teardown (#238) and loses the device in
the B0 probe (#223); on Windows RTX 3060 the Debug+RT suite loses the device (muyo-renderer #18). NVIDIA is
relaxed and outside current acceptance; those issues stay open for later driver work.

There is still **no passing heap-AS RT row**: direct `.Handle` is mismatched on all three RADVs, the renderer
RT heap cases skip on all three (4 graph cases skip on RDNA2 and RDNA4 in the RT subset; the RDNA3 full RT
build skips 5 — the four graph cases plus the cached RT pipeline), and the B0 probe creates the null-layout RT
pipeline and skips the trace. **New measured evidence (2026-12-18) de-risks the AS representation itself:**
passing the TLAS device address through root data and constructing `RaytracingAccelerationStructure(uint64)`
lowers to `OpConvertUToAccelerationStructureKHR` with no heap AS descriptor. Normal and descriptor-heap-flagged
null-layout **compute** pipelines returned a triangle hit (`CommittedStatus=1`, `t=2.00`, primitive/instance
0) with 0 validation errors/warnings on RDNA2, RDNA3 and RDNA4. The RT-pipeline (`TraceRay`) variant is still
unproven. Design D11's "RT waits on the driver rather than a second binding path" conflicts with the renderer's
RT goal and is superseded by this spike.

**Required.**

- Make the AS-representation decision the first item: a spike choosing between root-data BDA (leading
  candidate), the `VkShaderDescriptorSetAndBindingMappingInfoEXT` mapping path (fallback), or a named
  rejection. The choice must cover both compute ray queries and RT pipelines.
- Implement the chosen path: TLAS address via `PushData`/`AllocateRoot`; the graph keeps AS uses for build→read
  barriers and lifetime; fix the AS-read/build stages (with M4); handle 256-byte AS creation alignment and
  backing-buffer bits; avoid silent zero-hit paths.
- Prove both the ray-query and RT-pipeline `TraceRay` variants, and test no-RT-pipeline configuration,
  in-flight > 1, and async compute handover.
- Migrate renderer RT shaders (`.Handle` → address constructor), unskip/rewrite the RT heap cases on all three
  RADV rows, and make B0 trace on 16-byte AS implementations.
- Fix #287; leave #223/#238/renderer #18 recorded as open NVIDIA rows outside current acceptance, not release
  blockers. #19 is the old A7 checklist, not this tracker.

**Done when.** A ray query in a graph compute node reads a TLAS and returns the same hit as a CPU reference on
RADV RDNA2, RDNA3 and RDNA4; the chosen representation's RT tests pass and teardown is clean; the RT-pipeline
`TraceRay` variant is either proven or explicitly recorded as unsupported with a named capability decision. If
a driver truly cannot support a representation, the support matrix says so explicitly before the renderer
commits to RT on that row. No RTX 30 row is in the done-when.

**Issue:** [#399](https://github.com/v3c70r/Muyo/issues/399) — "Ray tracing: acceleration-structure
representation for RADV (root-data TLAS / mapping)"; [#223](https://github.com/v3c70r/Muyo/issues/223),
[#238](https://github.com/v3c70r/Muyo/issues/238), renderer [#18](https://github.com/v3c70r/muyo-renderer/issues/18)
stay open; [#19](https://github.com/v3c70r/Muyo/issues/19) is related and stays open.

### M6. Acceleration-structure ownership and build integration

**Evidence.** The graph declares acceleration structures, binds them through the heap and can derive
build→read barriers (the resource-use table has both directions). `IGraphAccelerationStructure` exists, but
`IGraphResourceAllocator` has no acceleration-structure creation, `ResourceDesc` is only
`variant<BufferResourceDesc, ImageResourceDesc>`, and `AddResource` cannot declare a graph-owned AS. Every AS
is therefore imported and host-owned. The renderer can live with that for a first RT pass, but BLAS/TLAS
builds, refits, scratch memory, compaction and double-buffered TLAS instances are then renderer-managed resource
lifetimes parallel to the graph's. The barrier half already exists; its AS-read stage depends on M4/M5, and
the build stage needs the AS feature enabled in the caller chain. Persistent graph-owned resources are rejected
at `inFlightCount > 1` (G2), which also constrains any graph-owned persistent AS.

**Required.**

- **Phase-3 minimum (P1):** keep AS host-owned, and document and test the import/update contract: import via
  `ImportResource`; stable address while alive (refit keeps it; recreation requires re-import and root
  refresh); in-node build uses the AS write barrier and read uses the AS read barrier with M4/M5's stage fix;
  backing-buffer bits and 256-byte creation offset; scratch ownership and lifetime; queue handover; in-flight
  rules (no concurrent rebuild; double-buffer via two imports or in-flight = 1); no graph-managed compaction or
  refit.
- **Full graph-owned AS (P2 follow-up):** add acceleration structures to the resource description and
  allocator, expose build/refit as a graph node capability, and provide scratch/lifetime handling with the same
  per-slot rules as other graph resources. Open design points: build-size declaration, transient vs persistent
  at in-flight > 1, scratch alignment/lifetime, and the unreachable BVH pool.

**Done when.** Either (a) the host-owned contract is documented, exercised by tests (build→ray-query/trace,
refit, queue handover, in-flight rule), and accepted as the library boundary; or (b) a graph allocates and
builds a TLAS through graph nodes and a ray-query node reads it, with lifetimes correct across in-flight
executions. The minimum is expected for phase 3; full graph-owned AS is a P2 follow-up and does not block it.

**Issue:** [#400](https://github.com/v3c70r/Muyo/issues/400) — "RenderGraph: acceleration-structure ownership
and build integration".

### M7. MSAA image resources and resolves

**Evidence.** `ImageResourceDesc` has no sample count and `MakeImageCreateInfo` hard-codes
`VK_SAMPLE_COUNT_1_BIT`; the graph cannot create a multisampled target. `PSODesc` already carries sample count
and sample shading, but a graph node cannot currently create a pipeline matching a multisampled graph image,
and there is no matching validation. `RESOLVE_ATTACHMENT` exists as a stub: it is counted as an attachment and
requires colour usage, but `BeginRendering` skips it entirely and there is no resolve pairing. There is no
alpha-to-coverage in `PSODesc`, and no sample mask or sample locations. #144 covers the resource side.

Audit additions: a **resolve-pairing API** is the main unstated gap — `RESOLVE_ATTACHMENT` alone cannot say
which target resolves from which source, in which mode, or whether it is colour or depth; a depth-resolve role
and queried modes are needed. **`D24_UNORM_S8_UINT` is unsupported on all three RADV rows** (RADV-wide; use
`D32_SFLOAT`/`D32_SFLOAT_S8_UINT`/`D16_UNORM`, all of which support 1/2/4/8 samples).
`VK_EXT_multisampled_render_to_single_sampled` is absent. Multi-layer views and multi-mip attachments are
broken today and are fixed by M12a.

**Required.**

- Sample count in `ImageResourceDesc`, with `RESOLVE_ATTACHMENT` validation against a resolve-capable target,
  plumbing through create-info, matching, the transient class and the pipeline key.
- Build-time format/sample support query; correct barriering and dynamic-rendering attachment setup for
  multisampled targets and resolves, including a resolve-pairing API (source→target, mode, colour vs depth),
  depth-resolve roles and queried modes.
- Pipeline matching: a mismatched sample count fails at `Build` with a named error.
- Expose alpha-to-coverage in the pipeline path (it stays with M7 for hair/foliage); sample mask and sample
  locations move to M13. Use `D32`/`D32S8` or a queried fallback, never a hard-coded D24S8.
- Tests for 2x/4x color and depth targets, resolve compatibility, and validation errors for unsupported
  formats.

**Done when.** A graph renders a 4x multisampled target, resolves it to a single-sampled target and samples
the result; 2x/4x cases and a depth resolve with queried modes pass; a pipeline with matching sample count
builds and runs and a mismatched one fails at `Build` with a named error; validation is clean on RADV RDNA2,
RDNA3 and RDNA4. This is the prerequisite for the hair MSAA visibility-buffer path and quality AA.

**Issue:** [#144](https://github.com/v3c70r/Muyo/issues/144) — "MSAA images and resolves", extended with
resolve pairing, depth roles/modes and pipeline matching; raised to P1 Graph parity and `api-change`.

### M8. 8-bit and integer-dot-product feature tiers

**Evidence.** #80: `shaderInt8` and 8-bit storage are not enabled, and the device owns the feature structs.
The four features — `shaderInt8`, `storageBuffer8BitAccess`, `uniformAndStorageBuffer8BitAccess` and
`shaderIntegerDotProduct` — are fields of device-owned Vulkan 1.2/1.3 structs, none set or queried; consumers
cannot supply the standalone structs alongside them (VUIDs 02830/06532). All four are **true on RDNA2, RDNA3
and RDNA4** (the rows also report F16/I16 and image-int64 atomics). FSR/XeSS are motivation and candidates, not
repo-verified requirements; quantized/ML workloads need the capabilities. Cooperative matrix stays optional
and separate: absent on RADV RDNA2, present on RDNA3 (14 sets) and RDNA4 (20 sets), compute-only; property
enumeration stays lazy (#72).

**Required.**

- Enable `shaderInt8`, `storageBuffer8BitAccess`, `uniformAndStorageBuffer8BitAccess` and
  `shaderIntegerDotProduct` where supported, exposed as four independent optional bits through M4's tier
  model and the device line.
- Report them through the device's capability/line output and test each with a small kernel that creates and
  dispatches.
- Add an unsupported-tier policy test (via device-free policy and `VK_LAYER_KHRONOS_profiles`) so devices
  without them still create at a lower tier.
- Keep cooperative matrix optional and separate; it is not a target RDNA2 feature.

**Done when.** Shaders using 8-bit storage/arithmetic and a DP4a kernel create and run on RDNA2/RDNA3/RDNA4
with a capability report, devices without them still create normally at a lower tier, and cooperative matrix
stays an independent optional tier.

**Issue:** [#80](https://github.com/v3c70r/Muyo/issues/80) — extended with integer dot product, the tier
model and unsupported-tier testing; linked to [#398](https://github.com/v3c70r/Muyo/issues/398).

## P2 — AAA platform and scale

These do not block the first meshlet or RT slices, but the library's layer is not AAA-ready until they are
addressed or explicitly scoped out. M12a is pulled forward to P1 because KTX2/mip textures are first-delivery
scope.

### M9. Documented binding matrix and heap-floor decision

**Evidence.** Muyo's design D1 makes the descriptor heap a hard requirement and explicitly keeps no fallback.
The renderer therefore cannot start at all on a device without the extension (the device layer and a
shaderless graph can run, but shader nodes fail `Build()` by name). Measured on 2026-12-18: **all three RADV
rows (RDNA2/RDNA3 on Mesa 26.3.1, RDNA4 on system Mesa 26.3.2) have `VK_EXT_descriptor_heap` and
`VK_KHR_shader_untyped_pointers`**;
AMDVLK lacks both (local `rg_tests`: 27 passed, 24 skipped); llvmpipe's heap support depends on the Mesa
version and is not hardware evidence. The AMD Windows driver package that advertises the extension lists RX
7000/9000, not RX 6000; DXVK disabled the extension on AMD's Windows driver for reported issues. **Windows
RDNA2 is untested pending AMD Windows driver capability, not permanently unsupported**, and no fallback tier
is approved now. The earlier "heap-only, RDNA2 via Linux/RADV" decision left Windows RDNA2 as an open
question rather than a settled exclusion; the reopened-by condition ("a supported consumer device without the
extension") is not met while Windows RDNA2 is untested. RDNA3.5 has no hardware; NVIDIA is relaxed and
outside current acceptance, with #223/#238/#233/#262/renderer #18 open for later driver work.

**Required / decision.**

- Keep the heap-only binding floor. Do **not** schedule a second binding tier now. Revisit if a supported
  consumer device is found to lack the extension (Windows RDNA2 is the candidate to watch).
- Write the supported-device matrix and amend D1 / `Consumers.md` / `RenderDevice.md` / `RenderGraph.md` /
  `AGENTS.md` to match: Linux/RADV Mesa 26.1+ (verified on 26.3.1 for RDNA2/RDNA3 and 26.3.2 for RDNA4) on
  RDNA2, RDNA3 and RDNA4; Windows RDNA2
  untested pending AMD driver capability; AMDVLK excluded; NVIDIA relaxed; RDNA3.5 no hardware; lavapipe not
  heap evidence.
- Add a heap-less `Build()` rejection test with a named error (on a device without the extension).
- Record RDNA2/RDNA3/RDNA4 runs; #408 tracks the hardware rows and RDNA4 host setup.

**Done when.** One of the following is written down and backed by a device run: (a) the supported matrix says
which OS/driver/GPU combinations are excluded, with the Windows RDNA2 row marked untested pending AMD driver
capability and the heap-less Build test in place; or (b) a second binding tier exists and the renderer's
shaders and graph run on a heap-less Windows RDNA2 device. Option (a) is the decision. A second tier would be
60–120+ engineer-days and is not recommended.

**Issue:** [#401](https://github.com/v3c70r/Muyo/issues/401) — "Device: supported-device binding matrix and
heap-floor decision"; hardware rows/setup in [#408](https://github.com/v3c70r/Muyo/issues/408).

### M10. Parallel command recording and thread-safe graph state (M10a / M10b)

**Evidence.** The builder is explicitly single-threaded; `Build()` and `Execute()` must not overlap. The
shader cache, pipeline cache and descriptor service are implicitly single-threaded (the descriptor heap
service is unsynchronised: one global execution index and ring cursor), and command pools are allocated per
device rather than per thread. The renderer does run `Build()` on a worker after `Execute()` returns while
GPU work is pending; that is allowed and must stay safe, but is not concurrent recording. There is no path to
record independent passes on worker threads or compile/build while another execution records. Concurrent
`Build()` + `Execute()` is a separate, larger item and is not required here. TSan is device-free/report-only
(#183) and CI has no TSan job; a GPU driver is uninstrumented.

**Required.**

- **M10a (contract, caches, pools):** document the builder/device threading model; make shared caches
  thread-safe (pipeline-cache access needs care; per-thread caches are an alternative); add per-thread or
  guarded command pools and define multiple-builder sharing/submission rules; add a device-free concurrency
  tag to the TSan suite.
- **M10b (parallel recording):** opt-in per builder, with precomputed per-node barrier batches, per-node
  command buffers, deterministic plan/barriers/descriptors/roots/trace independent of worker count, and a
  validation-clean GPU run.
- If M10b is deferred, **accept the written single-thread boundary** the Done-when permits and state it as a
  permanent library boundary so consumers can plan their job systems.

**Done when.** M10a's contract and tests land. M10b either passes (several heavy nodes recorded concurrently,
same barriers, validation clean, TSan report 0 on the device-free subset) or its deferral is recorded as an
explicit single-thread contract. M10–M12 can wait for the AAA-scale track but should be designed before the
graph API grows more single-threaded assumptions.

**Issue:** [#402](https://github.com/v3c70r/Muyo/issues/402) — "RenderGraph: parallel command recording and
thread-safe graph state" (split M10a/M10b in the body).

### M11. Transfer-capable upload/readback queue and topology

**Evidence.** `QueueType::COPY` explicitly records on the graphics queue, and `CreateDevice` selects only one
graphics family and (when present) one compute family. There is no transfer queue, so uploads compete with
rendering for the graphics queue and `SetData` uploads are synchronous.

**Measured hardware reality (2026-12-18): there is no transfer-only queue family on any of the three RADV rows.**
RDNA2: family 0 graphics+compute+transfer (1 queue), family 1 compute+transfer (4 queues), family 2 sparse-only.
RDNA3/RDNA4: family 0 graphics+compute+transfer (1 queue), family 1 compute+transfer (4 queues), families 2/3
video decode/encode, family 4 sparse-only (0 timestamp bits). Family 1 is the non-graphics transfer-capable
option on all three. AMDVLK's transfer-only family is excluded by the heap floor; llvmpipe is single-family.
Audit additions: the plan emits a cross-family wait only when families differ, so two queues in family 1 would
have **no execution-order wait edge**; access state resets each execution, so repeated transfers need
**last-owner tracking across executions**; `[test device]` currently under-reports families and mislabels a
single-family topology.

**Required.**

- Select a transfer queue in this order: transfer-only family → second queue on a transfer-capable
  **non-graphics** family (family 1 on all three RADV rows) → graphics fallback. Select by flags, not
  hard-coded family indices (family numbering differs between RDNA2 and RDNA3/RDNA4). Report the chosen mode
  in the topology line.
- Add the transfer queue, command pool and plan mapping. Emit a **same-family queue dependency wait** (execution
  order, no ownership release/acquire) for two queues in one family, separate from cross-family ownership
  transfers.
- Track **cross-execution ownership** (last-owner family) so a resource transferred every frame is correct;
  or constrain/document assignments. Keep the single-family fallback.
- Expose async upload/readback primitives without stalling the frame; `COPY` on the selected queue with
  ownership and timeline synchronization.
- Tests on the topology actually available (family 1's compute+transfer queues); keep a
  dedicated-transfer-only row that is **skipped loudly** when no host provides it.

**Done when.** A streaming upload runs on the selected queue concurrently with graphics work, with correct
ownership and barriers, and the execution plan names the queue. Multi-execution ownership is valid; the
topology line reports all families and the transfer mode; the dedicated-transfer-only test is skipped loudly
on RADV. This is a prerequisite for large-scene streaming, not for phase 1.

**Issue:** [#403](https://github.com/v3c70r/Muyo/issues/403) — "Device/RenderGraph: transfer-capable upload
queue and topology".

### M12. Image subresource ranges, per-use views and barrier correctness (M12a / M12b)

**Evidence correction (important).** The earlier claim that "barriers cover the whole image" was wrong. In
code **every image barrier is hard-coded to mip 0/layer 0** (`RenderGraphBarrier.h` at lines 321, 386 and 469;
`RenderGraphBuilder.cpp:3181` for the present transition), while `ImageResourceDesc` supports arbitrary
`mips`/`layers` and views span all levels. Multi-mip sampled/storage images are therefore **already
barrier-incorrect beyond mip 0**, independent of this feature. Multi-layer views are created as `2D` with
`layerCount > 1` (`VkGraphResourceAllocator.cpp:207–214`), violating
`VUID-VkImageViewCreateInfo-imageViewType-04973`; multi-mip attachments are not rejected and fail
dynamic-rendering validation (`VUID-VkRenderingAttachmentInfo-imageView-12486`). There is no per-use
subresource view: heap image descriptors use the full-range view, so per-mip sampling needs a per-use view, not
only barrier ranges.

**Required.**

- **M12a (P1; fix baseline correctness, 3–5 days):** use remaining mip/layer counts in all four barrier
  sites; add mip/layer regression tests; fix graph-owned views for `layers > 1` (`2D_ARRAY` or per-layer) and
  the present/queue-transfer paths; for attachments, either attach a single-mip/single-layer view or reject
  `mips != 1` attachment uses at `AddNode` with a named error. This is a prerequisite for KTX2/mip textures in
  the first delivery.
- **M12b (P2; 8–14 days):** add an optional image subresource range on uses and barriers (absent = whole
  image), validate it against declared/imported mip/layer counts, create/cache per-use subresource views and
  include them in the descriptor key, and track layout/hazard state per subresource with coalesced barrier
  ranges. A conservative whole-image fallback is allowed where disjoint tracking is unsafe (alias handovers,
  host writes, imported layout state, queue transfers). Add tests for per-mip upload/transition while another
  mip is sampled.

**Done when.** M12a's regression fix passes (a multi-mip image's mip 1 can be uploaded/transitioned while mip
0 is sampled, with correct barriers and no validation errors; multi-layer views and multi-mip attachments are
either valid or rejected by name). M12b extends this to optional per-use ranges and views. No hardware blocker
on RADV RDNA2/RDNA3/RDNA4; validation clean on all three.

**Issue:** [#404](https://github.com/v3c70r/Muyo/issues/404) — "RenderGraph: image subresource ranges, per-use
views and barrier correctness" (M12a fix early; links renderer [#2](https://github.com/v3c70r/muyo-renderer/issues/2),
[#29](https://github.com/v3c70r/muyo-renderer/issues/29), [#30](https://github.com/v3c70r/muyo-renderer/issues/30)).

### M13. Complete dynamic pipeline state and generic vertex input

**Evidence.** `PSODesc` exposes four blend factors and two blend operations, no independent-blend enable, no
blend constants, no logic-op, no depth bounds, no sample mask, sample locations or alpha-to-coverage, no
depth-bias clamp/float (the builder supports `depthBiasClamp`, but it is absent from `PSODesc`; dynamic bias
is static-only and `depthBiasConstant` is an integer cast to float), no configurable dynamic-state list, and
only two vertex layouts (`GENERIC`, `UI`). Some missing state is not reachable through the optional feature
fields at all: `PSODescFeatureSupport` covers only `depthClamp`, `fillModeNonSolid` and `sampleRateShading`,
and the builder sets `alphaToCoverageEnable = false`, `logicOpEnable = false`, `pSampleMask = nullptr`. #371
already applied the existing keyed fields (multisample, depth bias/clamp, stencil). Alpha-to-coverage stays
with M7 (hair/foliage); **sample mask and sample locations are owned by M13.** All three RADV rows expose
`independentBlend`, `logicOp`, `depthBounds`, `alphaToOne`, `sampleRateShading`, EDS1/2/3 and
`vertexInputDynamicState`; `VK_EXT_multisampled_render_to_single_sampled` is absent.

**Required.**

- Expand `PSODesc` (or provide a well-typed raw pipeline-state extension point) with the explicit list: all
  blend factors/ops, blend constants, independent blend, logic op, depth bounds, sample mask, sample
  locations, depth-bias clamp/float, a configurable dynamic-state list, and generic vertex input (caller
  binding/attribute descriptions, or an explicit no-vertex-input mode designed with M1). Alpha-to-coverage is
  delivered by M7 (#144); the shared `PSODesc` field it needs is designed with that work.
- Feature policy: enable and verify the optional core features these states depend on (`independentBlend`,
  `logicOp`, `depthBounds`, `alphaToOne`; `VK_EXT_sample_locations` is an extension) and reject declarations
  when disabled; tie the policy to M4's tier model when it exists.
- State storage/conversion/builder: own sample-mask words and sample-location structs in `PSODescVulkanState`;
  make the pipeline key cover every new field; define dynamic-state ownership (graph sets from `PSODesc` at
  `BeginRendering` or the node callback sets `vkCmdSet*`).
- **M13a** (blend/dynamic bias) is pulled earlier for compositing and transparency; **M13b** generic vertex
  input/dynamic list; **M13c** depth bounds, sample mask and sample locations (alpha-to-coverage stays in
  M7).

**Done when.** A transparent/composite pipeline with different per-attachment blend state, dynamic depth
bias, sample mask/locations and a custom vertex layout can be built through the graph without engine-specific
enum additions, and is validated on RADV RDNA2/RDNA3/RDNA4. The test covers the pipeline key per new field;
M13a can land independently for compositing.

**Issue:** [#405](https://github.com/v3c70r/Muyo/issues/405) — "RenderGraph: complete dynamic pipeline state
and generic vertex input".

## Not Muyo requirements for this renderer

These are deliberately outside the list so Muyo's backlog is not asked to absorb them:

- Meshlet/CLOD construction, culling, Hi-Z, indirect command generation and material resolution.
- Material graph evaluation, lighting, GI, denoising, upscaling algorithms and their LUTs/neural networks.
- Asset import, KTX2/BCn transcoding, texture mip generation and streaming policy. These are **first-delivery
  renderer prerequisites** (muyo-renderer [#2](https://github.com/v3c70r/muyo-renderer/issues/2),
  [#29](https://github.com/v3c70r/muyo-renderer/issues/29),
  [#30](https://github.com/v3c70r/muyo-renderer/issues/30)), not Muyo requirements. Muyo needs M11/M12 to make
  streaming efficient; M12a is needed before mipmapped/KTX2 textures are sampled.
- A second binding tier for Windows RDNA2 or AMDVLK. Windows RDNA2 is **untested pending AMD Windows driver
  capability**, not a fallback tier now; AMDVLK is excluded by the heap floor (M9). NVIDIA hardware is relaxed
  and outside current acceptance; #223/#238/#233/#262/renderer #18 remain open for later driver work.
- GPU work graphs and `VK_EXT_device_generated_commands` as a replacement for compute culling plus indirect
  draws. The chosen geometry design does not need them, and RDNA2 has no work-graph path.
- GPU-written root data (B4) as a requirement. Mesh shaders can read per-draw records from a GPU buffer via
  `DrawIndex` and BDA; B4 remains optional.
- Input-attachment, combined-sampler or YCbCr mapping for the descriptor heap. These are real direct-heap
  exceptions, but this renderer's material and lighting paths use sampled/storage images and storage buffers;
  they become requirements only if a pass is added that needs local read/YCbCr.
- Present, acquire, frame pacing, windowing, scene graph, jobs and the UI. These already live above Muyo.

Lower-priority AAA candidates, to schedule only when a feature needs them: asynchronous/background pipeline
compilation and prewarming, 64-bit image atomics for software rasterisation, fragment shading rate, opacity
micromaps, compute-shader derivatives, and shader subgroup/size controls. Each should enter through the
capability-tier model in M4 rather than as a new hard device feature.

## Suggested order

1. **M9 decision, G1 and the M1/M2 first slices** are the smallest items that let the first renderer delivery
   exist and be measured. M9 is paperwork (3–6 days) but closes the binding floor before formats freeze; G1
   (1–2 days) is required before Hi-Z; M1 and M2 are the real code blockers (first slices 4–6 and 5–8 days).
2. **M3 reduced** runs beside them or immediately after: it is a known divergence in the data shape the new
   geometry pass uses, but on the current RADV matrix it is a probe and documentation (2–4 days), not a
   critical-path fix. Keep the flattening workaround until NVIDIA rows return.
3. **M12a** (3–5 days) should land before any mipmapped/KTX2 texture work; it fixes a latent barrier/view bug
   on the current tree.
4. **M5 AS spike → M4 tiers → M5 graph integration → M6 minimal contract.** The AS spike is now proven at
   driver level for compute ray query on all three RADV rows; the RT-pipeline `TraceRay` variant and graph
   integration remain. Fix #287 alongside M4. M5 is the decision-heavy item; M4 is the API shape that keeps
   the feature optional at runtime.
5. **M7, M8 and M13a** follow for materials/AA: M8 with M4; M7 independently for phase 2/5; M13a for
   blend/dynamic bias when compositing starts.
6. **M11, M12b, M10a and M10b** can wait for the AAA-scale track or measurement justification; state the
   single-thread boundary for M10b now if it is deferred. M11 is the prerequisite for streaming, M12b for
   partial mip streaming, M10b only for CPU scale.

No requirement above should be accepted on a green llvmpipe run. The acceptance rows in the renderer plan name
**RADV RDNA2, RDNA3 and RDNA4** hosts (RDNA4 GPU0 as the performance host), and Muyo's own process requires
the same device rows for hardware claims. Windows rows stay untested pending AMD driver capability; no NVIDIA
row is a current gate.

## Tracking (2026-12-18)

All 18 new issues were filed and added to the project board, with anchor comments on the existing issues; no
source was changed by the filing pass. Canonical evidence commits: Muyo `d636ee7`, `muyo-renderer` `7c1be21`.
A 2026-12-18 evening pass then verified the working-tree snapshot on RDNA4 (system Mesa 26.3.2) and recorded
the results on [#408](https://github.com/v3c70r/Muyo/issues/408); local repo source was not changed.

| Requirement / workstream | Issue(s) |
| --- | --- |
| M1 — mesh-shader pipelines | [#397](https://github.com/v3c70r/Muyo/issues/397) |
| M2 — GPU timestamps / per-node timing | [#197](https://github.com/v3c70r/Muyo/issues/197) (extended; `api-change`) |
| M3 — heap structured-data reads | [#407](https://github.com/v3c70r/Muyo/issues/407) (reduced); [#233](https://github.com/v3c70r/Muyo/issues/233), [#262](https://github.com/v3c70r/Muyo/issues/262) open |
| M4 — runtime ray query + feature tiers | [#398](https://github.com/v3c70r/Muyo/issues/398); [#287](https://github.com/v3c70r/Muyo/issues/287) (raised to P1 Graph parity) |
| M5 — AS representation / RT correctness | [#399](https://github.com/v3c70r/Muyo/issues/399); [#223](https://github.com/v3c70r/Muyo/issues/223), [#238](https://github.com/v3c70r/Muyo/issues/238), renderer [#18](https://github.com/v3c70r/muyo-renderer/issues/18) open; [#19](https://github.com/v3c70r/Muyo/issues/19) related |
| M6 — AS ownership / build integration | [#400](https://github.com/v3c70r/Muyo/issues/400) |
| M7 — MSAA images/resolves | [#144](https://github.com/v3c70r/Muyo/issues/144) (extended; raised to P1; `api-change`) |
| M8 — 8-bit / integer-dot-product tiers | [#80](https://github.com/v3c70r/Muyo/issues/80) (extended) |
| M9 — binding matrix / heap-floor decision | [#401](https://github.com/v3c70r/Muyo/issues/401) |
| M10 — parallel recording / thread-safe state | [#402](https://github.com/v3c70r/Muyo/issues/402) |
| M11 — transfer-capable upload queue/topology | [#403](https://github.com/v3c70r/Muyo/issues/403) |
| M12 — subresource ranges / barrier correctness | [#404](https://github.com/v3c70r/Muyo/issues/404) (M12a fix early; P1) |
| M13 — dynamic pipeline state / generic vertex input | [#405](https://github.com/v3c70r/Muyo/issues/405) |
| G1 — per-attachment depth clear for reversed-Z | [#406](https://github.com/v3c70r/Muyo/issues/406) |
| RT hardening (old A7 checklist) | [#19](https://github.com/v3c70r/Muyo/issues/19) (comment: not the M4/M5 tracker; keep open) |
| Hardware rows / RDNA4 setup | [#408](https://github.com/v3c70r/Muyo/issues/408) |
| Renderer alpha-mask / importer | [muyo-renderer #29](https://github.com/v3c70r/muyo-renderer/issues/29) |
| Renderer mip chain / lazy upload / VRAM | [muyo-renderer #30](https://github.com/v3c70r/muyo-renderer/issues/30); KTX2 [muyo-renderer #2](https://github.com/v3c70r/muyo-renderer/issues/2) (first-delivery scope, board critical path) |
| Renderer meshlet compiler / package | [muyo-renderer #31](https://github.com/v3c70r/muyo-renderer/issues/31) |
| Renderer benchmark mode | [muyo-renderer #32](https://github.com/v3c70r/muyo-renderer/issues/32) |
| Renderer scene fetch manifest | [muyo-renderer #33](https://github.com/v3c70r/muyo-renderer/issues/33) |
| Renderer phase-1 tracker | [muyo-renderer #34](https://github.com/v3c70r/muyo-renderer/issues/34) |
| Renderer CI | [muyo-renderer #4](https://github.com/v3c70r/muyo-renderer/issues/4) (still open) |

Also filed/updated on the board: renderer [#2](https://github.com/v3c70r/muyo-renderer/issues/2) is now
first-delivery scope with critical path `Yes`; Muyo #144 and #287 were raised to `P1 Graph parity`; #197 and
#144 gained `api-change`. #265 is closed history; renderer #18 and Muyo #223/#238 stay open but are outside
current acceptance.
