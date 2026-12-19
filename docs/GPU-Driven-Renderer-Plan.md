# GPU-driven real-time renderer: plan for RADV RDNA2–RDNA4

**Status:** proposal, revised 2026-12-18, against `muyo-renderer` `7c1be21` and Muyo `d636ee7` (submodule). No
renderer feature in this plan has landed on `main` (`7c1be21`). A first offline asset slice — the Sponza fetch
manifest/script, the `muyo_assetc` meshlet compiler/package, texture mip generation with a reduced-resolution
import path, multi-scene import, and per-submesh transparency classification — is being developed **separately**
(renderer [#29](https://github.com/v3c70r/muyo-renderer/issues/29)–[#33](https://github.com/v3c70r/muyo-renderer/issues/33))
and is **not part of this document set**; measured counts below come from that prototype and will be re-verified
when it lands. The GPU mesh/visibility path, KTX2/BCn, lazy upload and alpha-mask rendering are not implemented. The
2026-12-18 pass updated the planning documents and filed the tracking issues (Muyo
[#397](https://github.com/v3c70r/Muyo/issues/397)–[#408](https://github.com/v3c70r/Muyo/issues/408),
renderer [#29](https://github.com/v3c70r/muyo-renderer/issues/29)–[#34](https://github.com/v3c70r/muyo-renderer/issues/34),
plus existing [#2](https://github.com/v3c70r/muyo-renderer/issues/2)/[#18](https://github.com/v3c70r/muyo-renderer/issues/18)/[#4](https://github.com/v3c70r/muyo-renderer/issues/4)).
**Input:** the "RDNA2+ Vulkan survey" attached to the planning session, checked against this tree, the Muyo
submodule, and the 2026-12-17/2026-12-18 hardware probes on the RDNA2, RDNA3 and RDNA4 hosts.
**Muyo side:** [Muyo-Requirements.md](Muyo-Requirements.md) lists the library requirements; the evidence and
feasibility assessment is in [Muyo-Requirements-Feasibility.md](Muyo-Requirements-Feasibility.md).

**Decisions taken on 2026-12-17:** keep the heap-only binding floor and track RDNA2 on RADV/Linux; write a
visibility buffer first; run the heap acceleration-structure/RT investigation in Muyo in parallel with the
geometry work; use Sponza Base + Ivy + Curtains + Trees (with Candles as the lighting variant) as the core
scene, a material lab for skin/hair, and Knight/Jungle Ruins later; Muyo changes are in scope.

**Decisions taken on 2026-12-18:** the Linux/RADV matrix is **RDNA2, RDNA3 and RDNA4**; RDNA4 GPU0 on
`qgu-big-brain` (AMD Radeon AI PRO R9700) is the preferred **performance** host and RDNA2/RDNA3 are
correctness/validation rows; **Windows** is untested pending AMD Windows driver capability (not permanently
unsupported); **NVIDIA** is relaxed/outside current acceptance; **AMDVLK** is excluded by the heap floor;
**RDNA3.5** has no hardware; **alpha-mask and KTX2/BCn/mips are first-delivery scope** ("make features complete
first", so clay/base Sponza is bring-up only); the scene suite is fetched as base + add-ons + Candles; hardware
access is resolved (`qgu-mini-builder` for RDNA3, `qgu-big-brain` for RDNA4); and issues/board tracking were
created.

The target is a real-time renderer whose geometry front-end is GPU-driven and whose shading is decoupled from
geometry. The first delivery is a **fixed-LOD meshlet front-end**: meshoptimizer preprocessing, GPU culling,
indirect mesh-shader rasterisation, and a visibility buffer, exercised on the textured, alpha-masked core scene.
Cluster LOD, software rasterisation, skinning and ray-traced lighting follow as separate slices, because
bundling them into the first cut would make neither correctness nor performance measurable.

## 1. What we are committing to

- **Hardware target:** Vulkan 1.4 on Linux/RADV **RDNA2, RDNA3 and RDNA4**. Performance evidence comes from
  RDNA4 GPU0 (Radeon AI PRO R9700); RDNA2 (Radeon 680M) and RDNA3 (Radeon 740M) are correctness/validation
  rows. Windows is untested pending AMD Windows driver capability (not permanently unsupported); AMDVLK is
  excluded by the heap floor; RDNA3.5 has no hardware; NVIDIA is relaxed and outside current acceptance. No
  RTX row gates acceptance.
- **Geometry:** `VK_EXT_mesh_shader` (mesh stage; task stage off by default) fed by compute culling, with
  meshoptimizer-generated meshlets. No CPU-generated per-submesh draws in the new path. Mesh limits measured on
  all three RADV rows: 256 output vertices/primitives and 32 KiB output memory per workgroup; the 64v/126t and
  128v/256t profiles fit.
- **Shading target:** a visibility buffer resolved by compute, not an expanded G-buffer. The current deferred
  path is the oracle and fallback until the new path reaches parity.
- **Tracing:** compute-shader `VK_KHR_ray_query`, starting with ray-traced shadows and diffuse GI (DDGI);
  broad path tracing and ReSTIR PT are not on the RDNA2 critical path. The TLAS representation is the root-data
  device-address path (Muyo M5 #399), proven for compute ray query on all three RADV rows; the RT-pipeline
  variant remains to prove.
- **Scope of the first delivery:** alpha-masked foliage and a textured core scene are in scope alongside the
  geometry front-end. KTX2/BCn texture loading, a full mip chain and VRAM/lazy-upload handling are first-delivery
  prerequisites, not phase-2 cleanup. Clay rendering is a bring-up milestone, not the final gate.
- **Measurement:** every feature lands with per-pass GPU time, counters, a device/driver fingerprint and a
  reproducible benchmark run. Performance claims name the device, host, driver, OS, resolution and commit, and
  carry the `[test device]` line.

Non-goals for the first delivery: cluster DAGs/LOD, software rasterisation, runtime streaming and residency
policy, skeletal animation and WPO, ray-traced GI beyond DDGI, advanced material lobes (skin/cloth/hair), and
upscaling. The data formats chosen in the first delivery must not prevent those. Alpha-mask, mip chains and
KTX2 are **not** in this non-goal list any more: they are first-delivery requirements.

## 2. What exists today

| Area | What is in the tree | Consequence |
| --- | --- | --- |
| Frame | `GBUFFER -> LIGHTING -> UI -> FINAL` in [`RenderPipeline.cpp`](../src/app/RenderPipeline.cpp); one swapchain image in flight and FIFO in [`helloVulkan.cpp`](../src/app/helloVulkan.cpp) | The CPU serialises submission and present; it is not a throughput harness yet. |
| Geometry | Four RGBA16F targets plus D32 in [`GBufferPass.cpp`](../src/app/Passes/GBufferPass.cpp); one `VkDrawIndexedIndirectCommand` per submesh, no culling in the app | The app path is not GPU-driven. A tested GPU frustum-culling compute path **already exists** (`shaders/prepareDrawCmdBuffer.comp.heap.slang`, `DRAW_COMMAND_BUFFER` count, async-compute test in `RenderGraphBuilderTest.cpp:3311–3710`) but is not wired into the app. The building block for culling and indirect count is there. |
| Bindings | Muyo's graph is **descriptor-heap-only**: Vulkan 1.4 plus `VK_EXT_descriptor_heap` and `VK_KHR_shader_untyped_pointers`; Muyo D1 explicitly keeps **no descriptor-set fallback** ([design](https://github.com/v3c70r/Muyo/blob/d636ee7/docs/DescriptorHeap-Bindless-Design.md)) | Measured: all three RADV rows have the heap extensions; AMDVLK lacks them; Windows is untested. A device without them cannot run the graph at all. This is a matrix decision (section 9), no longer the largest blocker. |
| Mesh stages | The device layer knows `VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT` and a caller can request the extension; a graph graphics node is validated as **exactly two modules** and `CreatePipelineFromPSODesc` assumes vertex + fragment; only `vkCmdDrawMeshTasksEXT` is loaded | A mesh + fragment pass needs a Muyo graph change (M1 #397), not only a shader. **Shader compilation and reflection already work**: SDK Slang 2026.17 compiles mesh modules with heap capabilities, and SPIRV-Reflect reports the mesh stage. |
| Ray tracing | `FEATURE_RAY_TRACING` is off by default; the app requests the RT-pipeline extension when it is on. There is no `VK_KHR_ray_query`. AS descriptor is 16 bytes on all three RADV rows while Slang's `.Handle` is 8, so the graph rejects RT nodes and the renderer RT heap cases skip | The RT pipeline path is not the target (section 5). A **root-data TLAS probe passes** for compute ray query on RDNA2, RDNA3 and RDNA4 (`OpConvertUToAccelerationStructureKHR`, normal and heap-flagged null-layout pipelines, 0 validation errors/warnings). The RT-pipeline `TraceRay` variant is unproven; there is **no passing heap-AS RT row** yet. |
| Assets | [`SceneImporter.cpp`](../src/Scene/SceneImporter.cpp) is ASCII-glTF only, rejects `alphaMode == MASK`, ignores `byteStride`/TANGENT/COLOR_0/doubleSided; textures are RGBA8 single-mip ([`Texture.h`](../src/RenderResources/Texture.h)) and loaded eagerly | Base Sponza exists only in `~/Downloads` (3.75 M tris, 2.05 M verts, 72 4K images, 27 OPAQUE + 1 BLEND, no MASK). Add-ons, Candles, Knight, Jungle Ruins and a material lab are absent. `72 × 4096² × 4 B ≈ 4.5 GiB` exceeds the RDNA2 host's 4.86 GiB and RDNA3's 4.50 GiB device-local budgets. Alpha foliage cannot be tested until Trees/Ivy are fetched; the textured core scene needs KTX2/mips/lazy upload. |
| Measurement | No GPU timestamps, pipeline statistics or benchmark mode. Muyo's graph trace has reserved timing fields, not measurements ([`RenderGraphTrace.h`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/RenderGraphTrace.h)) | The timing/counter work (M2 #197) has to be part of the plan, not a later cleanup. |

The device floor already enables `shaderDrawParameters` and `drawIndirectCount`; all three RADV rows expose mesh
shaders, ray query, RT pipeline, AS and 8-bit/dot-product/F16. The mesh-stage gap is pipeline shape, feature
verification, indirect-count loading and stage-aware cache keys — not the Vulkan floor, shader compilation or
reflection.

**Out-of-scope implementation (2026-12-18):** a separate first-slice implementation — meshlet compiler/package,
asset fetch script/manifest, and texture/mip/importer changes (tracked by renderer
[#29](https://github.com/v3c70r/muyo-renderer/issues/29),
[#30](https://github.com/v3c70r/muyo-renderer/issues/30),
[#31](https://github.com/v3c70r/muyo-renderer/issues/31) and
[#33](https://github.com/v3c70r/muyo-renderer/issues/33)) — is being developed in parallel and is **not part of
this document set**. A 2026-12-18 evening snapshot of that work was rebuilt and tested on RDNA4 (system Mesa 26.3.2):
default tests 141 cases (140 passed, 1 skipped)/39851 assertions, RT 147 cases (142 passed, 5 skipped)/39863
assertions, and `muyo_assetc` validated all four core packages (see §8 and the feasibility report §1.3). None of
it is committed or landed on `main` (`7c1be21`).

## 3. Target frame

```
 offline                     runtime, one render graph
 ───────                     ─────────────────────────────────────────────────────────────
 glTF / scene manifest  ──►  upload / AS build ──► geometry culling (compute)
      │                              │                    │
      ▼                              │                    ├─ instance cull
 meshoptimizer compiler              │                    ├─ meshlet / cluster cull + Hi-Z
 (.meshlets, bounds, cones,          │                    └─ indirect mesh-task commands
  material ranges, source IB/VB)     ▼                                  │
                                 previous depth / Hi-Z           mesh shader (hardware raster)
                                                                        │
                                                                 visibility buffer + depth
                                                                        │
                                                       material resolve and compute shading
                                                                        │
                                            ray-traced shadows ──► GI (DDGI first) ──► post / UI
```

Two rules keep the design honest:

1. **Geometry and material data are decoupled.** The visibility buffer stores IDs, not an expanded surface.
   The material pass is free to change without touching the culling or rasterisation code.
2. **GPU work stays on the GPU.** Cull counts, command buffers and visible lists are consumed by later GPU
   passes. CPU readback is allowed only for benchmark counters and never in the shipping path.

## 4. First delivery: fixed-LOD meshlet geometry

### 4.1 Offline compiler

Add an offline tool (working name `muyo_assetc`) that reads a glTF scene and writes a versioned binary mesh
package (muyo-renderer [#31](https://github.com/v3c70r/muyo-renderer/issues/31)). glTF stays the source of
transforms, materials and texture references; the package owns the GPU geometry layout.

- Use meshoptimizer's stable meshlet API (`meshopt_buildMeshletsFlex` / `...Spatial`, with the matching bounds and
  cone helpers). The submodule is meshoptimizer 1.3, so the APIs are present; at `7c1be21` it is built but
  unused by renderer code (working-tree meshlet work is noted after §2).
- A meshlet records its vertex range, triangle bytes, material range, alpha-mask flag, bounding sphere and
  normal cone; the package also keeps the vertex/index streams needed by material fetch and BLAS construction.
  Do not replace those streams with the meshlet encoding, because ray tracing needs ordinary triangles.
- Partition at material boundaries so a visibility-buffer pixel resolves its material without a lookup chain.
  Keep opaque, **alpha-masked** and special materials separable from the beginning; the first delivery renders
  the alpha-masked foliage, so the package must carry the mask flag and the UVs/material reference it needs.
- Store compressed at rest (meshopt vertex/meshlet codecs) and decode at load for the first delivery. Runtime
  decoding is a streaming problem and is deliberately not part of the first cut.
- Make the package self-describing and deterministic: tool version, source hash, meshlet profile, and offsets.
  A loader that sees another version must fail with a named error, not guess.
- **Meshlet profile is a measured choice, not a constant picked from a paper.** Start with a 64-vertex /
  126-triangle profile and generate alternatives (32/32, 64/64, 128/256) for experiments. The measured RADV
  limits allow up to 256 output vertices / 256 primitives / 32 KiB output per workgroup (identical on RDNA2,
  RDNA3 and RDNA4; preferred mesh workgroup invocations 128), so all four profiles fit. The target hardware
  disagrees about the best granularity: RDNA2 favours smaller meshlets in at least one published result, while
  AMD's RDNA3 guidance recommends 128/256. The compiler parameterises it; the shader's maximum outputs are a
  compile-time profile, so the benchmark must report the profile.
- Cluster LOD is phase 4. `clusterlod.h` is demo code in the meshoptimizer tree, not a stable library API;
  vendoring or reimplementing its DAG builder will be an explicit decision later.

### 4.2 GPU-driven visibility

New compute passes and one graphics pass:

1. **Instance culling.** Camera frustum and instance bounds; output visible instance IDs and a dispatch count.
   Instance transforms stay in GPU buffers.
2. **Hi-Z occlusion.** Build a Hi-Z pyramid from the previous frame's depth. Use two-phase occlusion culling:
   test with the previous Hi-Z, render the visible set to depth, rebuild Hi-Z, and test the previously
   occluded set again. Persist the per-instance/per-cluster visibility state across frames so geometry does
   not flicker. Use 32-bit reversed-Z depth (G1 #406 supplies per-attachment `0.0` depth clear), and handle
   NPOT edges by folding them rather than padding a power-of-two target (the survey's Granite finding). History
   buffers need an explicit ownership pattern: graph-owned persistent resources are rejected at
   `inFlightCount > 1` (G2), so use imported per-slot resources re-pointed each execution (#83) or keep
   in-flight = 1 for the benchmark.
3. **Meshlet culling.** Frustum, normal-cone backface and Hi-Z tests; append one indirect mesh-task command
   per surviving meshlet. The command references per-draw data through the mesh shader's `DrawIndex` built-in,
   which is available to mesh and task shaders on this API.
4. **Mesh shading.** One workgroup per meshlet; the mesh stage emits the meshlet's vertices and primitives
   directly from compressed meshlet buffers. No task shader. Draw with
   `vkCmdDrawMeshTasksIndirectCountEXT` from a count buffer the GPU wrote. A vertex-input pipeline is not
   involved.

Reasons this shape is the default:

- The survey's engineering evidence, and Granite's measurements in particular, put a task shader behind
  compute culling plus indirect draws on both AMD and NVIDIA. The task stage's ordering and memory path is a
  poor fit for a culling result that is already on the GPU.
- Compute culling can be inspected, tested and A/B'd independently of the raster stage. A task shader blends
  both into one pass whose performance is hard to attribute.
- The graph's existing barrier machinery handles buffers and images; it does not need to learn task-shader
  semantics to consume an indirect count buffer. The tested culling compute path already covers the
  compute→indirect-count hand-off.

Alpha-masked foliage is not a solid occluder. Keep it in a separate conservative bucket for Hi-Z, or render it
after the opaque occlusion pass; otherwise leaves create holes in the depth field and the culler removes
geometry that is actually visible. This is the first place the Intel Trees add-on affects the design, and it is
now in the first delivery rather than deferred.

### 4.3 Visibility buffer and the hand-off to shading

- The first version resolves a pixel to a meshlet/instance ID and a local triangle ID, plus the D32 depth used
  for visibility and Hi-Z. Whether the IDs live in one 64-bit target, two R32 targets, or another packing is an
  ADR to settle with the software-raster path; the constraint is that a pixel carries enough information to
  recover instance, triangle, material and depth without a CPU lookup.
- R32_UINT targets are not linearly filterable and both heap samplers are LINEAR, so the resolve reads IDs by
  nearest/texel fetch or storage, not linear sampling. Depth sampling coverage (G3) is the test for the first
  depth-consuming pass.
- A neutral debug resolve (linear material colour, then simple shading) exists only to inspect the ID buffer.
  The legacy GBUFFER and LIGHTING nodes stay available and remain the shipping output until phase 2.
- **Do not make the mesh shader write the legacy four-target G-buffer.** That would tie the new geometry path
  to the data layout the project is trying to retire and make the material work a rewrite of the geometry work.
  Ship both paths side by side and compare them with the same camera and transforms.
- For performance attribution, also keep a classic vertex-input path that writes the *same* visibility buffer
  with the same material-independent output. That is the fair baseline for mesh-shader vs input-assembly and
  for the culling gain; comparing a new visibility path against the old lit GBUFFER would measure shading, not
  geometry. RADV's NGG culling narrows the IA baseline gap, so the comparison must be reported with the same
  scene and camera.

### 4.4 Muyo work required before this can land

These are library changes. They need Muyo's tests and changelog, then a submodule bump; doing them as
renderer-local bypasses would leave the graph's barriers and pipeline cache blind to the mesh work.

- **M1** ([#397](https://github.com/v3c70r/Muyo/issues/397)): a graphics node shape for mesh + fragment (or a
  new queue/node kind), stage selection by shader reflection, pipeline creation without vertex input, and cache
  keys that include the stages; request and verify `VK_EXT_mesh_shader` (`meshShader`; leave `taskShader` off)
  and load `vkCmdDrawMeshTasksIndirectEXT` / `vkCmdDrawMeshTasksIndirectCountEXT`.
- **M2** ([#197](https://github.com/v3c70r/Muyo/issues/197)): GPU timestamps, per-node timing, an asynchronous
  query/readback API and counter support for the benchmark. Muyo's trace already defines the timestamp scope
  fields; it does not collect them.
- **G1** ([#406](https://github.com/v3c70r/Muyo/issues/406)): per-attachment depth/stencil clear values so
  reversed-Z depth clears to `0.0`; the current hard-coded `1.0f` blocks Hi-Z. **G2** is the persistent-resource
  contract at in-flight > 1 (use imported per-slot resources or in-flight = 1); **G3** is the D32 sampling test
  with the first depth consumer.
- **M9** ([#401](https://github.com/v3c70r/Muyo/issues/401)): the written binding matrix / heap-floor decision,
  which the plan depends on and which costs only paperwork.
- **M3** ([#407](https://github.com/v3c70r/Muyo/issues/407)): a RADV byte-exact heap probe and the documented
  NVIDIA divergence; off the critical path on the current matrix, but it covers the data shape the culling
  pass uses.
- **M12a** ([#404](https://github.com/v3c70r/Muyo/issues/404)): fix the hard-coded mip 0/layer 0 image barriers
  and the multi-layer view/multi-mip attachment handling before KTX2/mip textures are sampled.
- Ray-query support is a later Muyo slice (**M4** [#398](https://github.com/v3c70r/Muyo/issues/398), **M5**
  [#399](https://github.com/v3c70r/Muyo/issues/399), **M6** [#400](https://github.com/v3c70r/Muyo/issues/400)):
  enable `VK_KHR_ray_query`, compile query shaders, and implement the root-data TLAS representation (section 5).
- Shader compilation rules for mesh stages already work with the pinned SDK Slang 2026.17, and reflection
  already reports the mesh stage; they are **not** a Muyo change.

### 4.5 Acceptance

- Offline tests: every input triangle appears in exactly one meshlet; bounds contain their vertices; two runs
  on the same input produce the same package; version/hash mismatches are rejected; alpha-mask and material
  ranges are carried in the package.
- GPU tests against a CPU reference: frustum and cone culling, Hi-Z visibility, and the no-culling case agree
  with a brute-force reference. A moving-camera sequence must not drop geometry when two-phase history is
  active. No validation errors with synchronization validation on. G1 (reversed-Z clear) and G3 (D32 sampling)
  are covered by tests.
- Visual equivalence: with culling disabled, the mesh-shader visibility buffer and the classic input-assembly
  visibility reference agree at the ID/depth level; no missing or flickering triangles under motion.
- No per-object CPU draw submission, and no GPU-to-CPU readback except the benchmark's explicit counters.
- **Alpha-mask foliage and a textured core scene are in the final gate.** Render the core Sponza scene with its
  real materials and KTX2/mip textures, including the Trees/Ivy alpha-masked foliage, with a moving camera.
  Clay rendering is a bring-up milestone only; a geometry path that cannot render the textured, alpha-masked
  core scene is not accepted.
- **KTX2/BCn textures, a full mip chain and VRAM/lazy-upload handling are first-delivery prerequisites**
  (muyo-renderer [#2](https://github.com/v3c70r/muyo-renderer/issues/2),
  [#29](https://github.com/v3c70r/muyo-renderer/issues/29),
  [#30](https://github.com/v3c70r/muyo-renderer/issues/30)); the scene fetch manifest
  ([#33](https://github.com/v3c70r/muyo-renderer/issues/33)) is required before add-ons can be tested.
- Performance gate: measure input assembly, mesh shader without culling, and mesh shader with one-phase/two-phase
  culling at the same resolution and visibility output. Performance runs use **RDNA4 GPU0** (preferred; named
  host and `[test device]` line) with RDNA2/RDNA3 as correctness rows and relative A/B evidence. Absolute FPS
  targets wait for the phase-0 baseline; a mesh-shader path that is slower than input assembly at equal visible
  geometry has to be explained before it becomes the default.
- Hardware rows: RADV RDNA2, RDNA3 and RDNA4. No RTX gate, no llvmpipe acceptance, and Windows rows remain
  untested pending AMD Windows driver capability.

## 5. Ray-traced geometry and alpha-tested foliage

- BLAS geometry comes from the same processed vertex/index streams. Static Sponza content is built once; the
  Candles variant adds lights, not triangles. Animated objects need GPU skinning and a BLAS rebuild/refit path
  (phase 4) and are not in the first delivery.
- Ray queries need a TLAS in a shader. That was the hard part, and the AS representation is now de-risked on
  the current matrix: passing the TLAS device address through root data and constructing
  `RaytracingAccelerationStructure(uint64)` lowers to `OpConvertUToAccelerationStructureKHR` with no heap AS
  descriptor, and a normal plus a descriptor-heap-flagged null-layout compute pipeline returned the correct
  triangle hit (`CommittedStatus=1`, `t=2.00`, 0 validation errors/warnings) on **RDNA2, RDNA3 and RDNA4**.
  This is compute ray query only: the **RT-pipeline `TraceRay` variant is unproven**, and the direct `.Handle`
  heap AS path remains mismatched (AS descriptor 16 bytes vs Slang's 8-byte stride) on all three rows, so
  **no passing heap-AS RT row exists yet**. The renderer RT heap graph cases skip on all three hosts (the RDNA3
  full RT build skips 5 RT cases; RDNA2 and RDNA4 RT subsets skip 4); the null-layout RT pipeline itself
  creates. A renderer-side RT design commits to ray-query compute first and to RT-pipeline `TraceRay` only after
  the M5 spike proves that variant.
- The Muyo work is M4 (runtime ray query/tiers), M5 (AS representation: root-data BDA leading, mapping fallback)
  and M6 (phase-3 minimum: documented host-owned AS contract). NVIDIA rows (#223/#238/renderer #18) stay open
  but are outside current acceptance; #287 is not NVIDIA-specific and must be fixed.
- Alpha-tested leaves cannot be ignored by ray-traced shadows/GI, and the trees/Ivy are now in the first
  delivery. Start with an alpha-aware any-hit ray query for the tree cards, measure the divergence cost on
  RDNA2/RDNA3 and RDNA4, and evaluate an opacity-micromap or proxy path only where the hardware exposes it. Do
  not put alpha cards into the BVH as opaque solid triangles and call the result correct.
- RDNA2 has no hardware SER and traversal uses LDS state; RDNA4's cooperative matrix (20 sets, compute-only) is
  not a traversal feature and stays optional. Start with bounded, low-divergence queries (shadow rays, then
  DDGI probes), one active query per thread, in compute. ReSTIR PT, path tracing and a "full" ReSTIR pipeline
  are not on the target list until the low-divergence paths have budgets.

## 6. Lighting, GI and materials after the geometry milestone

These are not in the first delivery, but they determine the interfaces that delivery must leave open.

- **Material resolve:** visibility-buffer resolve into a compact surface record, evaluated in coherent screen
  regions (the survey's 8×4 compute shade binning is the starting hypothesis, not yet a measured decision).
  Material logic and its texture sampling live here; geometry passes stop at IDs.
- **First-delivery asset prerequisites (moved earlier):** KTX2/BCn texture compression, a full mip chain, and
  the alpha-mode/material metadata the scenes need are now **first-delivery** work, not phase-2 cleanup
  (muyo-renderer [#2](https://github.com/v3c70r/muyo-renderer/issues/2),
  [#29](https://github.com/v3c70r/muyo-renderer/issues/29),
  [#30](https://github.com/v3c70r/muyo-renderer/issues/30)). Single-level uncompressed 4K textures are both
  aliased and too large: 72 4K RGBA8 images are ≈4.5 GiB against the RDNA2 host's 4.86 GiB and RDNA3's 4.50 GiB
  device-local budgets. Muyo M12a ([#404](https://github.com/v3c70r/Muyo/issues/404)) must land first.
- **PBR core:** multi-scatter GGX, clearcoat, anisotropy; then the survey's fabric/SSS set. Cloth sheen and
  foliage translucency can use the curtains and trees. Human skin SSS and hair need a controlled material scene
  because the Intel samples contain neither a character with skin nor hair (the Animated Knight is an armoured
  character, not a skin/hair asset).
- **Lighting:** direct lighting with ray-traced shadows first, then DDGI as the first GI target. If a
  screen-space probe/radiance-hash or ReSTIR DI stage is added, it comes after the probe baseline. The survey's
  recommendation to avoid ReSTIR PT on RDNA2 matches the lack of hardware SER and the frame budget.
- **Noise and reconstruction:** choose the denoiser only once the ray-query passes and motion vectors exist.
  FSR 4.1.2's Vulkan INT8 availability, NRD on Vulkan/NRI and A-SVGF are candidates; M8
  ([#80](https://github.com/v3c70r/Muyo/issues/80)) exposes the four optional 8-bit/dot-product capabilities on
  all three RADV rows, and cooperative matrix is a separate optional tier (present on RDNA3/RDNA4, absent on
  RDNA2). None of these is assumed by this plan until tested on the target matrix.

## 7. Scene programme

The samples page currently offers the Sponza base, its add-ons and Jungle Ruins. The right first combination is
the same scene family, not the trillion-triangle showpiece.

| Set | Contents | What it adds | When |
| --- | --- | --- | --- |
| **Core** | Sponza Base + Ivy + Colorful Curtains + Trees (all glTF), with **Candles** as the lighting variant | Photogrammetry-derived dense geometry, full-geometry foliage, cloth, coloured indirect bounce. Measured core input: **12,833,689 triangles**, 8,092,238 position entries, 454 primitives, 179 nodes, 87 images; 35 OPAQUE + 2 BLEND + **0 MASK**, 11 doubleSided. Compiled at 64v/126t Flex: 151,789 meshlets, 331,352,848 bytes. Ivy is full-geometry OPAQUE foliage; Trees `LeafSpring` is BLEND and base `dirt_decal` is BLEND, so **no core file exercises alpha-mask** — the derived-override vs transparency decision is tracked in the separate asset-pipeline slice (renderer #29) | First delivery (textured, alpha-masked core scene) and the main geometry/RT scene |
| **Candles** | Sponza base plus Emissive Candles (glTF) | Thousands of light sources and emissive flames: the stress for direct-light sampling, RT shadow rays and GI | Required lighting variant of the core suite; may need a light subset on iGPU/shared-memory budgets |
| **Knight** | Animated Knight (Maya/ABC/FBX/USD, **no glTF**) | A rigged character for dynamic geometry, GPU skinning and BLAS updates; metallic armour for reflections. It is not a skin/cloth showcase | Phase 4; needs conversion/import work |
| **Jungle Ruins** | 4 GB package, USD/Blender, **no glTF**; over a trillion total triangles and millions of instances | Virtual geometry, cluster LOD, streaming and instanced ray tracing at a scale no fixed-LOD pipeline can hold | Phase 4 and later, as the stress target, not the bring-up target |
| **Material lab** | A small custom scene with calibrated patches/props; no Intel requirement | Skin SSS, hair, sheen and BRDF validation that the samples do not cover | Phase 2/5, but designed early |

Why not Jungle Ruins first: its geometry is only interesting with a cluster hierarchy, residency and streaming
that do not exist yet, and it has no glTF. Starting there would force three unsolved systems at once. Sponza
with Ivy, Curtains, Trees and Candles already exercises the meshlet, alpha-mask, material-boundary and
many-light cases at a scale large enough to expose culling and memory problems.

Practical notes:

- **The Sponza assets are fetched, hash-verified and outside git.** The fetch script, manifest and provenance
  live in the separate asset-pipeline slice (renderer #33); the core group is base + Ivy + Curtains + Trees
  (~7.1 GB download, ~2.78 GiB extracted). Candles is in the manifest and cached archive, but its extraction and
  lighting-variant run are pending. Knight, Jungle Ruins and the material lab are not in the Sponza manifest;
  their conversion prerequisites are named in the asset-pipeline slice and remain phase 4/5.
- Record actual triangle, vertex, meshlet, texture and memory counts after conversion; published scene counts
  differ by version and renderer. The measured core fingerprint from the separate slice is
  **12,833,689 triangles / 151,789 meshlets / 331,352,848 package bytes** at 64v/126t Flex. Base Sponza alone is
  3,747,018 triangles, 2,049,137 position entries, 405 primitives, 155 nodes, 72 4K images (27 OPAQUE + 1 BLEND,
  2 doubleSided).
- Keep scene binaries, textures and packages out of git; the Intel page licenses the downloads under Creative
  Commons Attribution, and both the fetched directories and derived packages carry a per-package
  `credits_license.txt` / `.NOTICE`. Commit scripts, manifests, camera paths and result metadata.

## 8. Performance and portability tracking

Performance tracking is a first-class subsystem, sized to the fact that the renderer has no CI yet
([#4](https://github.com/v3c70r/muyo-renderer/issues/4)) and that performance now has a named host.

**Instrumentation**

- A benchmark mode that runs fixed camera paths, fixed frame counts and fixed resolutions against an offscreen
  target with no vsync/present pacing (muyo-renderer [#32](https://github.com/v3c70r/muyo-renderer/issues/32)).
  It records a JSON result per run and exits. The normal interactive path uses the same render graph and
  feature switches; only presentation and timing capture differ.
- GPU timestamps around each graph pass and the whole frame, CPU submit time, present/wait time, and the
  Vulkan queue timestamps' validity and clock-domain information. Measured timestamp periods: RDNA2 10 ns
  (families 0/1 at 64 valid bits, sparse family 0); RDNA3 10.019 ns (families 0–3 at 64 bits, sparse family 4
  at 0); RDNA4 10 ns (families 0–3 at 64 bits, sparse family 4 at 0). Calibrated-timestamp extensions are
  present on all three, but calibrate device↔host, not queue↔queue; do not sum timestamps across unrelated
  clock domains. Muyo's trace metadata is the right place for the scope description.
- Counters written by the GPU and read back asynchronously in benchmark mode only: submitted/visible
  instances, meshlets and triangles; reject reasons; LOD distribution; visibility-buffer occupancy;
  ray-query counts; memory high-water marks. Counters are a feature, so they get tests and a debug view.
- Asset load time, preprocessing time, BLAS build/refit time, pipeline compilation time and VRAM peak. A
  triangle count without the one-time cost and memory of its acceleration structure is not a complete result.
- Fixed environment fingerprint: commit, dirty state, build type, compiler and SDK versions, shader hashes,
  scene package hash, GPU name/PCI IDs/host, Vulkan API version, driver name/version, OS and kernel, loader,
  queue topology, validation state, enabled extensions and features, resolution, camera path, frame count and
  warm-up. A result without the fingerprint is not comparable. On RDNA4 the host name and the GPU's PCI BDF
  (`0000:03:00.0`) are part of the fingerprint, because two identical R9700s are present.
- Reports: per-pass median and p95/p99, frame distribution, GPU utilisation proxies, CPU time and VRAM. Use at
  least three repetitions with a warm-up; discard shader/pipeline compilation frames. On machines without
  locked clocks, record that; RDNA4's core/memory clocks are observed but not locked.

**Measured RADV rows (2026-12-18)**

Common to all three RADV rows: RADV, Vulkan 1.4.363, SDK and validation layer 1.4.363; Mesa 26.3.1 on RDNA2
and RDNA3, Mesa 26.3.2 on RDNA4 (updated 2026-12-18 evening). `VK_EXT_descriptor_heap` + `VK_KHR_shader_untyped_pointers`; `maxPushDataSize=256`,
`maxResourceHeapSize=UINT64_MAX`, reserved ranges 0. Descriptor sizes: sampler/image/buffer/AS
**16/64/16/16** on RDNA2, **16/32/16/16** on RDNA3 and RDNA4; **AS descriptor size is 16 bytes on all three**
(Slang `.Handle` is 8 → direct stride mismatch). Mesh shader + task shader; 256 output vertices/primitives,
32 KiB output memory; `meshShaderQueries=false`. Ray query, RT pipeline and AS; `accelerationStructureIndirectBuild=false`,
`accelerationStructureHostCommands=false`; AS scratch alignment 256. **No transfer-only queue family on any of
the three**; family 1 is compute+transfer (4 queues) on all three (RDNA2 family 2 sparse; RDNA3/RDNA4 families
2/3 video decode/encode and family 4 sparse). `D24_UNORM_S8_UINT` unsupported on all three (RADV-wide); D32,
D32S8 and D16 work with MSAA 1/2/4/8. 8-bit (`shaderInt8`, storage/uniform 8-bit), `shaderIntegerDotProduct`,
F16/I16 and image-int64 atomics true on all three; `independentBlend`, `logicOp`, `depthBounds`, `alphaToOne`,
`sampleRateShading` true; EDS1/2/3 + `vertexInputDynamicState`; `VK_EXT_custom_border_color` present.
`VK_KHR_unified_image_layouts` present on RDNA3/RDNA4, absent on RDNA2; `VK_EXT_multisampled_render_to_single_sampled`
and `VK_EXT_ray_tracing_position_fetch` absent. Cooperative matrix: **absent on RADV RDNA2**, present on RADV
RDNA3 (rev 2, 14 sets of 16×16×16, compute only, int8/F16) and RDNA4 (20 sets: FP8, int8, BF16, FP16, compute
only). The root-data BDA TLAS probe passes on all three (compute ray query; normal and heap-flagged null-layout
pipelines; triangle hit, `t=2.00`, 0 validation errors/warnings); RT-pipeline `TraceRay` is untested.

| Row | Hardware | OS / driver / toolchain | Measured state | Role |
| --- | --- | --- | --- | --- |
| **RDNA2** — `qgu-z13` | Radeon 680M (Rembrandt, `1002:1681`, iGPU), 5.30 GiB device-local (~4.86 GiB budget), 232 extensions | RADV, Mesa 26.3.1, Vulkan 1.4.363, SDK/VVL 1.4.363; RADV selected by disabling the AMD implicit layer | Heap 16/64/16/16, AS=16; mesh, RT; coop matrix absent; D24S8 unsupported; no transfer-only family; BDA probe passes. Muyo `tests` 1012/95; `rg_tests` 49+2/657 (default), 50+1/658 (RT); renderer default 127 (126+1)/1855, RT subset 6 (2+4). | Correctness/validation row; reference RADV row; not representative AAA performance |
| **RDNA3** — `qgu-mini-builder` | Radeon 740M (RADV PHOENIX2, Phoenix2 `1002:15c8`, iGPU, PCI `0000:09:00.0`), 5.25 GiB device-local (~4.50 GiB budget), 249 extensions; 12 cores, 14 GiB RAM | RADV, Mesa 26.3.1, Vulkan 1.4.363, SDK/VVL 1.4.363; no AMDVLK ICD/IPC, no AMD implicit layer | Heap 16/32/16/16, AS=16; mesh, RT; coop matrix 14 sets; D24S8 unsupported; no transfer-only family; BDA probe passes. Muyo `tests` 1012/95; `rg_tests` 49+2/656 (default), 50+1/657 (RT); renderer default 127 (126+1)/1854, RT full 133 (128+5)/1866, RT subset 6 (2+4). | Correctness/validation row; independent review host; not representative AAA performance |
| **RDNA4** — `qgu-big-brain` | 2× AMD Radeon AI PRO R9700 (RDNA4, `1002:7551`, gfx1201, 32 GiB each); RADV/Mesa 26.3.2 reports `AMD Radeon AI PRO R9700 (RADV GFX1201)`. GPU0 `0000:03:00.0` (ASRock `5413`, `renderD129`/`card2`) used; GPU1 `0000:83:00.0` busy (~34 GB VRAM) and untouched; ASPEED display GPU. 32 cores, 125 GiB RAM, PCIe 5.0 ×16 | **System RADV Mesa 26.3.2** + SDK/loader/VVL 1.4.363 under `~/local/vulkansdk-1.4.363`; X11 + Wayland GLFW build verified (needs `libxkbcommon-dev`, supplied user-space); system loader 1.3.275 is bypassed by the SDK loader env. Root still needed for SDK/VVL system-wide install and `libxkbcommon-dev` | Heap 16/32/16/16, AS=16; mesh, RT; coop matrix 20 sets; D24S8 unsupported; no transfer-only family; BDA probes pass. Muyo `tests` 1012/95; `rg_tests` 49+2/656, 50+1/657. Separate first-slice snapshot rebuilt + full tests in **Debug and Release**: default **141 (140+1)/39851, RT 147 (142+5)/39863** each, 5 RT skips on AS=16; `muyo_assetc` validates all four core packages. Perf sanity: ~611 GB/s copy, ~19.6 TFLOP/s simple FMA. | **Preferred performance host**; correctness/validation row; GPU0 only |
| **RDNA2 Windows / AMD** | RX 6000 | Windows / AMD driver | Untested; pending AMD Windows driver capability (heap availability on RX 6000 is the open question). Not permanently unsupported; no fallback tier approved now. | Pending — not a current gate |
| **RDNA3.5** | Ryzen AI / Radeon 800M-class | Linux/RADV, Windows/AMD | No hardware or driver evidence. | Not in matrix |
| **NVIDIA RTX 30/40/50** | RTX 3060 (Windows), RTX 3090 (Linux), later cards | NVIDIA drivers | Relaxed and outside current acceptance. #233/#262 (structured-buffer reads), #223/#238 and renderer #18 (heap RT) stay open for later driver work; no current hardware rows. | Out of matrix |
| **AMDVLK** | Local AMDVLK 2025.Q2.1 | Linux | Lacks `VK_EXT_descriptor_heap` and untyped pointers; excluded by the heap floor; local `rg_tests` 27 passed / 24 skipped. | Excluded |
| **llvmpipe** | Mesa 26.3.1 | Linux | Correctness/validation only; heap support depends on the Mesa version; never hardware or performance evidence. | Validation only |

**RDNA4 system-stack setup, GPU selection and verification (2026-12-18 evening).** System Mesa is now 26.3.2
(`/usr/share/vulkan/icd.d/radeon_icd.json`); the SDK loader/VVL 1.4.363 remains under
`~/local/vulkansdk-1.4.363` and is sourced before runs. `DRI_PRIME=pci-0000_03_00_0!` selects GPU0 and remains
mandatory; `MESA_VK_DEVICE_SELECT=1002:7551!` still selects **GPU1** (PCI bus 0x83) on Mesa 26.3.2 because Mesa
keeps the last `vid:did` match — it must not be used on this twin-GPU host. `AMD_VULKAN_ICD=AMDVLK` is an AMDVLK
switching variable and has no effect here because AMDVLK is not installed (only RADV + llvmpipe enumerate);
the documented AMDVLK switch, if it is ever installed, is `AMD_VULKAN_ICD=RADV`. GPU1 runs another workload
(~34 GB VRAM in use; likely an inference job) and must not be touched. X11 dev headers are installed and
sufficient; GLFW's Wayland backend additionally needs `libxkbcommon-dev` (not system-installed; supplied
user-space under `~/local/devdeps/root`, pkg-config 1.6.0). A 2026-12-18 working-tree snapshot (base `7c1be21`
plus the separate uncommitted first-slice WIP) was rebuilt with CMake/GCC 13.3, GLFW Wayland+X11, `tests`, `muyo_assetc`, `helloVulkan`
and `Shaders`, plus the RT configuration `-DFEATURE_RAY_TRACING=ON`; Release builds of both configurations
were built and run too. On GPU0 with validation: default **141 cases (140 passed, 1 skipped)/39851 assertions**
in 29 s; RT **147 cases (142 passed, 5 skipped)/39863 assertions**; Release counts identical; the 5 RT skips are
the AS=16-vs-8 RT heap gate. `helloVulkan --help` runs; the GUI was not started
because the SSH session has no display. `muyo_assetc --inspect` validated the four fetched core packages
(SHA-256 matching the separate asset-pipeline slice's fingerprint record, renderer #33) and the compiler built
`assets/triangle`.
The earlier prebuilt-binary RT subset (6 cases, 2 passed/4 skipped, 14 assertions) is superseded. Remaining root
work: system-wide SDK/loader/VVL 1.4.363, `libxkbcommon-dev` (and optional XCB/Wayland dev packages), persistent
`DRI_PRIME`; a display session is needed for the GUI app.

**Profilers, capture and CI.** No RGP, Nsight Graphics or heap-capturing RenderDoc is available on the RADV
hosts; RenderDoc cannot currently capture the descriptor-heap path (Muyo #303), so do not make a capture-based
claim on a heap-only build without Nsight Graphics or an equivalent. Hardware CI is not required for this plan;
the committed result record and the named-host run are. The renderer has no CI yet (#4), so the first
benchmark wrapper must be runnable by hand on every host. Every hardware claim names the device, host, Mesa,
loader, validation layer and the `[test device]` line.

## 9. Blockers and decisions

### Blockers

1. **Windows RDNA2 / AMD Windows driver capability is pending, not settled.** The graph and app cannot start
   without `VK_EXT_descriptor_heap` + `VK_KHR_shader_untyped_pointers`, and Muyo has chosen no descriptor-set
   fallback. The AMD Windows package that advertises descriptor heap (25.30.17.02) lists RX 7000/9000, not
   RX 6000; DXVK disabled the extension on AMD's Windows driver for reported issues. Windows RDNA2 is **untested
   pending AMD Windows driver capability** and is not permanently excluded; no fallback tier is approved now.
   This blocks a Windows platform claim, not the first meshlet implementation; revisit if a supported consumer
   device is found to lack the heap.
2. **Ray tracing has no passing heap-AS hardware row yet.** The root-data TLAS probe passes for compute ray
   query on RDNA2/RDNA3/RDNA4, which de-risks the representation, but the RT-pipeline `TraceRay` variant is
   unproven and the direct `.Handle` heap AS path still mismatches (AS=16 vs 8) on all three rows. The renderer
   RT heap graph cases skip on all three. This blocks the RT-shadow/GI phases, not phase 1. It needs Muyo
   M5 (#399) with M4 (#398) and M6 (#400), plus real-GPU runs on all three RADV rows.
3. **The graph cannot create a mesh pipeline yet.** M1 (#397) is a Muyo change and a bounded prerequisite for
   the first delivery. The gap is understood and filed; it is not an external blocker.
4. **Alpha-mask/KTX2 first-delivery scope adds renderer prerequisites.** Base Sponza only is in `~/Downloads`;
   the add-ons/Candles are absent; the importer rejects MASK and ignores strides/TANGENT/COLOR_0/doubleSided;
   there is no KTX2/mip chain and RGBA8 textures alone exceed the iGPU budgets. Fetch manifest (#33), importer
   (#29), KTX2/mips/VRAM (#2/#30) and Muyo M12a (#404) are required before the textured, alpha-masked core
   scene can render. This is tracked work, not an external unknown.
5. **RDNA4 has one usable GPU and a partially system-wide stack.** GPU1 is busy with another workload (~34 GB
   VRAM in use); GPU0 is the only performance/validation GPU. System Mesa 26.3.2 is installed and the renderer
   rebuild + full tests are verified on GPU0; the SDK loader/VVL 1.4.363 and `libxkbcommon-dev` still live
   under `$HOME` until root installs them system-wide. RDNA3.5 has no hardware. These limit convenience, not the
   plan.
6. **The renderer has no CI (#4).** Benchmark and hardware runs are manual and named-host; that is accepted for
   now.

### Decisions

1. **Binding policy and matrix.** Accepted: keep the heap-only floor; Linux/RADV RDNA2, RDNA3 and RDNA4 form
   the matrix (Mesa 26.1+; verified on 26.3.1); RDNA4 GPU0 is the performance host; RDNA2/RDNA3 are
   correctness/validation rows. Windows RDNA2 is untested pending AMD Windows driver capability, not
   permanently unsupported; AMDVLK is excluded by the heap floor; NVIDIA is relaxed and outside current
   acceptance; RDNA3.5 has no hardware. No second binding tier is scheduled; M9 (#401) records the matrix and
   the heap-less Build rejection test, and revisits if a supported consumer device lacks the heap.
2. **RT AS representation.** Accepted: root-data TLAS device address + `OpConvertUToAccelerationStructureKHR`
   is the leading candidate, now proven for compute ray query on all three RADV rows; the
   `VkShaderDescriptorSetAndBindingMappingInfoEXT` mapping path is the fallback. The spike/decision is first;
   the RT-pipeline `TraceRay` variant remains to prove. NVIDIA rows (#223/#238/renderer #18) stay open but are
   out of matrix; #287 is fixed regardless.
3. **Visibility buffer first.** Accepted. The first geometry delivery writes IDs and leaves the legacy
   GBUFFER/LIGHTING path in place for comparison; phase 2 resolves materials.
4. **Scene suite.** Accepted: Sponza Base + Ivy + Curtains + Trees, with Candles as the lighting variant, is
   the core; alpha-masked foliage is rendered in the first delivery; Knight and Jungle Ruins are later; a small
   custom material lab covers skin/hair. The fetch manifest (#33) is required before add-ons can be used.
5. **Muyo changes are in scope.** Accepted: changes are authored as Muyo PRs with their tests, then a renderer
   submodule bump. The first Muyo changes are M1 (#397), M2 (#197), G1 (#406), M9 (#401) and M12a (#404); RT
   follows with M4/M5/M6. A renderer-local bypass is faster now and more expensive later.
6. **Alpha-mask and KTX2 are first-delivery scope.** Accepted: "make features complete first". The plan does
   not cut to clay/base Sponza only; importer (#29), KTX2/BCn/mips/VRAM (#2/#30), the fetch manifest (#33) and
   M12a (#404) move into phase 0/1, and the final phase-1 gate includes the textured, alpha-masked core scene.
   Clay is a bring-up milestone.
7. **Hardware access resolved.** `qgu-mini-builder` (192.168.0.226) is the RDNA3 host; `qgu-big-brain`
   (192.168.0.92) is the RDNA4 host, GPU0 only (`DRI_PRIME=pci-0000_03_00_0!`), GPU1 untouched. System Mesa is
   26.3.2; SDK/loader/VVL 1.4.363 stay under `$HOME` until a root install; the renderer rebuild and full tests
   were verified on GPU0 on 2026-12-18 evening. RDNA3.5 has no hardware.
8. **M6 scope.** Accepted: phase 3 uses a documented and tested host-owned AS contract (M6 minimum); full
   graph-owned AS is a P2 follow-up and does not block the first RT pass.
9. **Performance evidence.** Accepted: RDNA4 GPU0 (Radeon AI PRO R9700) is the preferred performance host;
   RDNA2/RDNA3 provide correctness/validation and relative A/B rows. Every performance claim names the host and
   carries `[test device]`; no llvmpipe performance claims, no RTX gate.

### Technical choices I would make without further discussion

- Meshlet size: parameterised, default chosen by measurement; start at 64v/126t. Keep task shaders out.
- First visibility format: two R32 ID targets plus D32 depth for the hardware path; do not freeze the final
  64-bit layout until the software-raster path exists.
- Hi-Z: 32-bit reversed-Z depth (G1), previous-frame two-phase occlusion, NPOT edge folding, persistent
  visibility history via imported per-slot resources or in-flight = 1 (G2).
- RT: compute `VK_KHR_ray_query` with the root-data TLAS; shadow rays then DDGI; no ReSTIR PT on RDNA2.
- Benchmark every pass and counter on every claim; names, versions, host, PCI BDF and scene hashes travel with
  results.

## 10. Delivery sequence and gates

| Phase | Scope | Gate |
| --- | --- | --- |
| **0. Enablement** | M9 matrix decision (#401); G1 depth clear (#406); M1 mesh pipeline (#397); M2 timestamps (#197); request/verify the mesh extension; benchmark mode (#32); scene fetch manifest (#33), importer alpha-mask/GLB/doubleSided/tangent (#29), KTX2/BCn/mips/VRAM (#2/#30), M12a (#404); baseline the legacy path | A trivial mesh+fragment descriptor-heap pipeline renders through the graph with validation clean on RADV RDNA2, RDNA3 and RDNA4 (RDNA4 build/test path verified on 2026-12-18; M1 mesh draw still to prove), and a GPU-written indirect count path is validated. The core scene (base + add-ons) is fetched and imported with alpha-mask and KTX2/mips; a baseline run record exists on RDNA4 GPU0 (performance) and the correctness rows. No RTX gate. |
| **1. GPU-driven geometry (this request)** | Meshlet compiler (#31); instance and meshlet culling; two-phase Hi-Z; indirect mesh-shader visibility pass; debug resolve; IA reference; alpha-mask foliage bucket; textured core scene; tests and first performance matrix | Section 4.5. Geometry correctness against references; no per-object CPU draws; reported culling and mesh-shader gains on the same visibility output; the textured core scene with alpha-masked Trees/Ivy renders on RADV RDNA2/RDNA3/RDNA4 (correctness) and RDNA4 GPU0 (performance); validation clean; no RTX gate. |
| **2. Visibility-buffer shading core** | Material resolve and compute shading bins; existing PBR port; material lab; retire the legacy GBUFFER/LIGHTING path when parity is reached; M13a (#405), M7 (#144), M8 (#80) as AA/upscaling/compositing needs them | The core scene renders with real materials on the same geometry path; a material-lab baseline exists; per-pass timing is stable on the RADV rows. |
| **3. Ray-traced lighting and GI** | M4 (#398), M5 (#399), M6 minimum (#400); root-data TLAS; ray-traced shadows; DDGI; motion/denoise prerequisites; alpha-aware foliage queries | RT passes run with validated correctness on RADV RDNA2, RDNA3 and RDNA4; the BDA compute ray query and the RT-pipeline variant are proven (or the variant is recorded as unsupported with a named decision); budgets recorded; alpha-masked trees do not leak through opaque proxies; no NVIDIA gate. |
| **4. Virtual geometry and animation** | Cluster DAG, LOD selection, software raster for tiny clusters, streaming; M11 (#403), M12b (#404), M10 (#402), dynamic BLAS (#399/#400); GPU skinning; Knight and a Jungle Ruins stress run | Cluster LOD throughput beats fixed LOD on dense views without visible popping; streaming keeps memory bounded; animated geometry updates its tracing structure correctly; performance on RDNA4 GPU0. The dedicated-transfer-only row is only satisfiable if hardware provides it. |
| **5. Advanced materials and reconstruction** | Skin SSS, hair, full fabric set, clearcoat/anisotropy refinement, denoiser and upscaler choice; M7 (#144), M8 (#80), M13 (#405), M4 tiers (#398) | Material-lab images and scene passes match references; denoising/upscaling is measured on every row rather than assumed. |

Phase 4's LOD/provider work can start in parallel once phase 1's culling and Hi-Z interfaces exist. Phases 2
and 3 both depend on phase 1's data format but not on each other's shading internals. Do not merge phase 1 and
phase 3: a ray-query failure would then hide a meshlet or culling failure.

**Effort (engineer-days, excluding review latency and CI/doc overhead).** Phase 0 renderer ≈**18–28 days**
(previous 10–15 + importer 3–5 + KTX2/mips/VRAM 5–8 + assets 2–4) and Muyo phase 0 ≈**8–12 days** (M1 4–6,
M2 4–6) plus G1 (1–2 days), i.e. roughly 5–8 weeks to the first mesh + indirect-count smoke test, benchmark mode and
textured/alpha-mask core-scene bring-up. Phase 1 is ≈**50–70 renderer days** (previous 40–60 + alpha-mask,
add-ons and culling consequences), i.e. 12–18 weeks for one engineer on the full core scene. Phase 3 RT needs
M4 (#398) ≈6–10, M5 (#399) ≈6–10 (+4–8 mapping fallback) and M6-minimum (#400) ≈2–4 after the spike. Full
M1–M13 is ≈**105–185 engineer-days** end-to-end (Muyo plus the renderer/toolchain slices the audits assign to
them; feasibility report §0/§3); M12a and M13a are pulled earlier, and M6-minimum is the phase-3 scope.

## 11. Sources and existing records

- Intel GPU Research samples: <https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-research/samples.html>
  (Sponza Base, add-on packages, Jungle Ruins; download sizes and package descriptions).
- Muyo descriptor-heap design, decisions D1–D13 and the RADV/RTX/llvmpipe evidence:
  [`docs/DescriptorHeap-Bindless-Design.md`](https://github.com/v3c70r/Muyo/blob/d636ee7/docs/DescriptorHeap-Bindless-Design.md).
- **2026-12-17 hardware and audit evidence:** RADV RDNA2 probe, BDA TLAS probe, Muyo `d636ee7` and renderer
  `7c1be21` baselines, and the per-requirement audit reports; summarised in
  [Muyo-Requirements-Feasibility.md](Muyo-Requirements-Feasibility.md) §1 and §9.
- **2026-12-18 hardware rows:** RDNA3 row on `qgu-mini-builder` (RADV PHOENIX2 / Radeon 740M; capability probe,
  BDA probes, Muyo/renderer baselines) and RDNA4 row on `qgu-big-brain` (2× Radeon AI PRO R9700, GPU0; system
  Mesa 26.3.2 + SDK 1.4.363, BDA probes, Muyo baselines, performance sanity; evening working-tree rebuild and
  full renderer test pass of the separate first-slice snapshot, `muyo_assetc` validation), summarised in the
  feasibility report §1.2–§1.4 and
  tracked in [#408](https://github.com/v3c70r/Muyo/issues/408).
- Muyo issues: [#397](https://github.com/v3c70r/Muyo/issues/397) (M1 mesh pipelines),
  [#197](https://github.com/v3c70r/Muyo/issues/197) (M2 trace timings),
  [#406](https://github.com/v3c70r/Muyo/issues/406) (G1 depth clear),
  [#407](https://github.com/v3c70r/Muyo/issues/407) (M3 reduced), [#398](https://github.com/v3c70r/Muyo/issues/398)
  (M4 tiers), [#399](https://github.com/v3c70r/Muyo/issues/399) (M5 AS representation),
  [#400](https://github.com/v3c70r/Muyo/issues/400) (M6 AS ownership), [#144](https://github.com/v3c70r/Muyo/issues/144)
  (M7 MSAA), [#80](https://github.com/v3c70r/Muyo/issues/80) (M8 8-bit/dot), [#401](https://github.com/v3c70r/Muyo/issues/401)
  (M9 matrix), [#402](https://github.com/v3c70r/Muyo/issues/402) (M10 parallel recording),
  [#403](https://github.com/v3c70r/Muyo/issues/403) (M11 transfer-capable queue), [#404](https://github.com/v3c70r/Muyo/issues/404)
  (M12 subresource ranges), [#405](https://github.com/v3c70r/Muyo/issues/405) (M13 dynamic state),
  [#408](https://github.com/v3c70r/Muyo/issues/408) (hardware rows/setup).
- Existing NVIDIA evidence and issues: [#238](https://github.com/v3c70r/Muyo/issues/238) (RTX 3090 heap RT),
  [#223](https://github.com/v3c70r/Muyo/issues/223) (RTX 3090 device loss),
  [#262](https://github.com/v3c70r/Muyo/issues/262) (heap structured-buffer member reads on NVIDIA),
  [#233](https://github.com/v3c70r/Muyo/issues/233) (offset drop, suspected), and the renderer's
  [#18](https://github.com/v3c70r/muyo-renderer/issues/18) (RTX 3060 device loss in the RT suite). All stay
  open and are outside current acceptance.
- Renderer issues: [#2](https://github.com/v3c70r/muyo-renderer/issues/2) (KTX2, now first-delivery scope),
  [#4](https://github.com/v3c70r/muyo-renderer/issues/4) (CI),
  [#29](https://github.com/v3c70r/muyo-renderer/issues/29) (alpha-mask/importer),
  [#30](https://github.com/v3c70r/muyo-renderer/issues/30) (mips/lazy/VRAM), [#31](https://github.com/v3c70r/muyo-renderer/issues/31)
  (meshlet compiler), [#32](https://github.com/v3c70r/muyo-renderer/issues/32) (benchmark mode),
  [#33](https://github.com/v3c70r/muyo-renderer/issues/33) (scene fetch), [#34](https://github.com/v3c70r/muyo-renderer/issues/34)
  (phase-1 tracker).
- AMD Software Adrenalin 25.30.17.02, "Expanded Vulkan Extension Support":
  <https://www.amd.com/en/resources/support-articles/release-notes/RN-RAD-WIN-25-30-17-02-EXPANDED-VLK-SUPPORT.html>
  (compatibility list for that driver package).
- DXVK v3.2 release notes: <https://github.com/doitsujin/dxvk/releases/tag/v3.2> ("Disabled
  `VK_EXT_descriptor_heap` on AMD's Windows driver due to reported issues").
- Khronos `DrawIndex` reference: <https://docs.vulkan.org/refpages/latest/refpages/source/DrawIndex.html>
  (draw index is available in task, mesh and vertex shaders, including indirect draws).
- meshoptimizer meshlet API and `clusterlod.h` in `thirdparty/meshoptimizer` (v1.3).
- Muyo RenderGraph shader/pipeline shape: [`RenderGraphBuilder.h`](https://github.com/v3c70r/Muyo/blob/d636ee7/src/RenderGraph/RenderGraphBuilder.h)
  and its node validation; Muyo's mesh-stage support is currently limited to the device stage filter.
- For measured scene complexity, the CESCG 2025 paper "Resolution-Matched Virtual Shadow Maps" reports
  approximately 12 M triangles for Intel Sponza with Ivy, Curtains and Trees. The separate asset-pipeline slice's
  converter count is **12,833,689 triangles** (base + Ivy + Curtains + Trees) at 64v/126t Flex; the full package
  table and fingerprint are tracked with that slice (renderer #33).

## Tracking (2026-12-18)

| Area | Issue |
| --- | --- |
| M1 mesh-shader graph pipelines | [#397](https://github.com/v3c70r/Muyo/issues/397) |
| M2 GPU timestamps / per-node timing | [#197](https://github.com/v3c70r/Muyo/issues/197) |
| G1 depth clear for reversed-Z | [#406](https://github.com/v3c70r/Muyo/issues/406) |
| M3 reduced RADV probe / NVIDIA divergence | [#407](https://github.com/v3c70r/Muyo/issues/407) |
| M4 runtime ray query + tiers | [#398](https://github.com/v3c70r/Muyo/issues/398) |
| M5 AS representation | [#399](https://github.com/v3c70r/Muyo/issues/399) |
| M6 AS ownership / build integration | [#400](https://github.com/v3c70r/Muyo/issues/400) |
| M7 MSAA images / resolves | [#144](https://github.com/v3c70r/Muyo/issues/144) |
| M8 8-bit / integer-dot-product tiers | [#80](https://github.com/v3c70r/Muyo/issues/80) |
| M9 binding matrix / heap-floor decision | [#401](https://github.com/v3c70r/Muyo/issues/401) |
| M10 parallel recording / thread-safe state | [#402](https://github.com/v3c70r/Muyo/issues/402) |
| M11 transfer-capable upload queue/topology | [#403](https://github.com/v3c70r/Muyo/issues/403) |
| M12 subresource ranges / barrier correctness | [#404](https://github.com/v3c70r/Muyo/issues/404) |
| M13 dynamic pipeline state / generic vertex input | [#405](https://github.com/v3c70r/Muyo/issues/405) |
| Hardware rows / RDNA4 setup | [#408](https://github.com/v3c70r/Muyo/issues/408) |
| Renderer alpha-mask / importer | [#29](https://github.com/v3c70r/muyo-renderer/issues/29) |
| Renderer mip chain / lazy upload / VRAM | [#30](https://github.com/v3c70r/muyo-renderer/issues/30); KTX2 [#2](https://github.com/v3c70r/muyo-renderer/issues/2) |
| Renderer meshlet compiler / package | [#31](https://github.com/v3c70r/muyo-renderer/issues/31) |
| Renderer benchmark mode | [#32](https://github.com/v3c70r/muyo-renderer/issues/32) |
| Renderer scene fetch manifest | [#33](https://github.com/v3c70r/muyo-renderer/issues/33) |
| Renderer phase-1 tracker | [#34](https://github.com/v3c70r/muyo-renderer/issues/34) |
| Renderer CI | [#4](https://github.com/v3c70r/muyo-renderer/issues/4) |
| RTX 3060 RT / NVIDIA rows (open, outside acceptance) | renderer [#18](https://github.com/v3c70r/muyo-renderer/issues/18); Muyo [#223](https://github.com/v3c70r/Muyo/issues/223), [#238](https://github.com/v3c70r/Muyo/issues/238), [#233](https://github.com/v3c70r/Muyo/issues/233), [#262](https://github.com/v3c70r/Muyo/issues/262) |
