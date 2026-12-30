# Changelog

All notable changes to `muyo-renderer` are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). The process contract is the Muyo
repository's `AGENTS.md` (this repository has no copy). A change to a guarantee the library's
`docs/Consumers.md` names is owned by the library's changelog; this one records the consumer's move
when such a change lands, and the renderer's own changes.

## [0.1.0] - unreleased

### Added

- **GPU-driven visibility: alpha-tested (cut-out) layers** (#48). `MeshletFlag::AlphaMask` meshlets are
  no longer mis-occluded by the single stored candidate. `meshletCull` now also feeds a cut-out command
  stream (`MeshletCutoutDrawData`, one command per 64-triangle slice of an AlphaMask meshlet) and
  `MeshletVisibility` adds a second mesh+fragment node after the opaque one, into the same R32_UINT ID
  targets and D32 depth (loaded, not cleared). Its Slang fragment stage samples the alpha mask at the
  interpolated UV and `discard`s a texel below `alphaMaskCutoff` before the depth test writes, so the
  nearest *alpha-passing* fragment is the one stored: a failed texel shows the opaque or cut-out geometry
  behind it (cards over cards at any depth) instead of the clear colour. Because Slang 2026.17 does not
  emit `PerPrimitiveEXT` on a fragment input, the cut-out mesh stage emits unshared vertices and carries
  the triangle ID as a flat vertex attribute; `DoubleSided` cut-out meshlets still rasterise with
  `CullMode::NONE`. `MeshletScene` uploads a UV stream only for scenes with AlphaMask candidates;
  `MeshletVisibilityPassCreateInfo` takes the alpha mask image, sampler-heap index and cutoff, and the app
  supplies an opaque 1×1 fallback mask so `--meshlet-package` scenes with cut-out geometry keep drawing
  until a per-material mask exists. Tests: three stacked quads (opaque far/middle, checker `AlphaMask`
  DoubleSided near) with pass/fail/behind/background census and resolved-image comparison; two cut-out
  layers whose failing texels fall through to the farther cut-out and then the opaque quad; rear-camera
  double-sided cut-out; and an AlphaMask-free static scene that declares no cut-out stream and matches
  the reference pixel for pixel.
- **GPU-driven visibility: per-frame dynamic vertex streams for skinned characters** (#49).
  `MeshletScene::SetDynamicPositionRange` declares a vertex range whose positions may change every frame;
  `UpdatePositions` (and `UpdateNormals` for the optional `float4` normals stream, enabled by
  `MeshletSceneCreateInfo::bWithNormals`) writes the CPU copy and a host-visible staging mirror.
  `MeshletVisibilityPass` adds a COPY node ahead of the cull that records `vkCmdCopyBuffer` for exactly
  the changed ranges (`MeshletScene::GetLastUploadBytes`, coalesced per stream) into the persistent GPU
  buffers — the scene's buffers are never recreated. `SetMeshletDynamic` marks a meshlet's bounds as
  consumer-owned (cull keeps its sphere and skips the rest-pose normal cone);
  `UpdateMeshletBounds` refreshes that sphere through the same upload path (the records stream), so a
  meshlet whose rest-pose bounds are outside the frustum is drawn once animated in and culled again once
  out. Tests: ±1 X moves and sub-range/disjoint updates against the CPU reference with the copy-size
  guard; a rest-pose-outside quad animated in (conservative sphere and refreshed bounds, including the
  animated-back-out cull); a static meshlet beside a dynamic one; the normals stream read back; and an
  unchanged static-scene checksum/frame.
- **`helloVulkan` meshlet visibility debug path** (#34, phase-1 app integration).
  `helloVulkan --meshlet-package FILE` (one package per scene file, in order) now renders the scene
  through `MeshletCull -> MeshletVisibility -> MeshletResolve -> UI -> Final` instead of
  GBUFFER/LIGHTING; without the option the legacy path is unchanged. `MeshletSceneLoader` joins imported
  glTF nodes to packages by the `(file, glTF mesh, primitive)` source ids now recorded on `Submesh`,
  using `GatherDrawLists()` world matrices and skipping transparent submeshes until the alpha pass
  exists. The importer records the compiler's FNV-1a source hash on every submesh and the loader rejects
  a package compiled from a different file, so order-only CLI pairing cannot silently bind the wrong
  scene; all join validation runs before the scene is mutated, and the transparent-omission count
  includes transparent-only nodes. `helloVulkan` now builds its camera with explicit
  `glm::perspectiveRH_ZO` (standard Vulkan `[0,1]`) rather than macro/link-order-dependent
  `glm::perspective`. `MeshletVisibilityPass` accepts an optional per-execution `cameraProvider`;
  `MakeReversedZProjection`/`CameraPositionFromView`/`BuildMeshletCamera` convert the app camera's
  standard projection and view to the reversed-Z inputs the pass consumes. `MeshletResolvePass` fetches the two
  R32_UINT targets and D32 depth through the descriptor heap and writes a deterministic
  meshlet/instance/triangle palette shaded by reversed-Z depth to the composite (visibility targets are
  now `SAMPLED`); this is a visibility debug view, not material lighting. `SceneImportOptions::loadTextures`
  lets the meshlet path skip glTF material texture decode/upload (the debug resolve does not sample
  them); the default remains true for the GBUFFER path. Tests add the camera helpers, a moving-camera
  provider driving culling and resolve across executions, and the importer-to-package join through
  `MeshletSceneLoader` (distinct node transforms, exact source ids/hashes, multi-primitive nodes,
  duplicate/null/out-of-range/mismatch rejections and transparent-only omission).
- **GPU-driven geometry slice 1: meshlet GPU data, GPU culling and mesh-shader visibility** (#34, Muyo M1).
  The renderer now consumes `.muyomesh` packages in a first headless GPU meshlet path. The runtime package
  loader is split into `muyo_meshpackage` (the offline glTF compiler stays top-level in `muyo_assets`), and
  `MeshletScene` flattens packages into positions, meshlet vertex/triangle streams, GPU bounds and
  `(instance, meshlet)` candidates; package profile, contiguous meshlet grouping and stream ranges are
  validated transactionally, and the scene is frozen at `Upload()` (24-bit instance limit included).
  `MeshletVisibilityPass` adds a compute cull node (sphere-vs-frustum plus perspective normal-cone, cone
  skipped for double-sided meshlets) that writes
  `VkDrawMeshTasksIndirectCommandEXT` commands/count and a parallel draw-data array, consumed by a
  mesh+fragment visibility node through `SV_DrawIndex` and `vkCmdDrawMeshTasksIndirectCountEXT`. The pass
  writes two R32_UINT ID targets (meshlet; instance + triangle packing) and a D32 reversed-Z depth target
  (clear 0, `CompareOp::GREATER`). Culling stays conservative for arbitrary affine instances: the sphere
  bound uses column lengths for orthogonal axes and the Frobenius norm for shear, the normal cone is tested
  only for similarity transforms and transforms its axis with the adjugate (so reflections flip geometric
  facing correctly); non-uniform/sheared instances skip the cone test. The fragment stage is GLSL so
  `perprimitiveEXT` emits the interface decoration Slang 2026.17 omits on fragment inputs (slang #7019).
  Tests compare GPU culling against a CPU reference (frustum, cone/backface, double-sided, uniform,
  non-uniform, mirrored and sheared instance transforms, and all-visible capacity), compare GPU IDs and
  depth against a CPU rasterizer at 64×64 (non-identity instance, a compiler-produced package, a
  64-vertex/98-triangle profile meshlet and multiple packages), and cover count reset, empty candidate
  lists, repeated builder use, rejected ungrouped/oversized packages and post-upload mutation. This slice
  is headless: app/scene-node wiring, debug resolve, alpha-mask
  bucketing, Hi-Z/two-phase visibility, BDA draw records and the input-assembly reference remain stacked
  follow-ups; `helloVulkan` still renders its legacy GBUFFER path.
- **Offline meshlet compiler and versioned mesh package** (#31). A top-level-only `muyo_assetc`
  target converts ASCII glTF/GLB primitives to Meshoptimizer-compressed meshlet packages:
  per-primitive meshes, meshlet vertex/triangle ranges, bounding spheres and normal cones,
  per-meshlet material and alpha/double-sided flags, a 72-byte interleaved vertex layout (position,
  normal, tangent, colour, UV0/UV1), FNV-1a content/source hashes, and a self-describing header that
  records the profile, builder mode and optimize level. `--inspect` re-runs the loader as a validator;
  `--meshlet-vertices/--meshlet-triangles/--meshlet-mode` select 32/32, 64/64, 64/126 and 128/256
  profiles and Flex/Spatial partitions; `--notice` writes the CC-BY sidecar for a derived package.
  The loader rejects bad magic/version/hash/layout with named errors. Docs are in
  [`docs/MeshPackageFormat.md`](docs/MeshPackageFormat.md) and [`docs/AssetPipeline.md`](docs/AssetPipeline.md);
  offline coverage is in `src/tests/AssetCompilerTests.cpp`.
- **Sponza scene fetch manifest, script and scene fingerprint** (#33). `scripts/fetch_assets.py` and
  `scripts/manifests/intel_sponza.json` verify and extract the Sponza base, Ivy, Curtains, Trees and
  Candles packages into `.cache/assets/intel_sponza`, carry each package's `credits_license.txt`, and
  write provenance. The core scene (base + Ivy + Curtains + Trees) is fetched and measured:
  12,833,689 triangles, 454 primitives, 87 images, 151,789 meshlets at 64v/126t Flex, 331,352,848
  package bytes. `scripts/fingerprints/intel_sponza_core.json` records the counts and hashes. The
  measured data shows **no core material is `MASK`**: Ivy is full-geometry opaque and Trees
  `LeafSpring` is `BLEND`, so the alpha-mask decision is called out in `docs/AssetPipeline.md` §3.1.
- **Full CPU mip chains and a reduced-resolution texture import path** (#30, partial). RGBA8 textures
  now generate a complete mip chain (floor-halving dimensions, odd-size coverage) and upload every
  level; the material sampler uses `maxLod = VK_LOD_CLAMP_NONE` and material samples use implicit
  derivatives. `helloVulkan --max-texture-size N` halves a texture until it fits N before building the
  chain, which brings base Sponza's 72 4K images into the RDNA2 budget (measured 35.16 s for base
  import at 1024 on the 680M). CPU-only coverage is in `src/tests/TextureMipsTests.cpp`. KTX2/BCn,
  lazy upload and VRAM high-water counters are still open.
- **Multi-scene import and preview options** (#29, #33). `SceneManager::LoadScenesFromFiles` imports
  several glTF files into one shared world, makes empty/duplicate scene names unique, and uploads the
  combined meshes once. `helloVulkan` accepts multiple scene paths plus `--max-texture-size`,
  `--sun-intensity` (directional-light preview override; Sponza Base authors its lights at zero),
  `--camera` (explicit eye/target preview camera), and prints import/bounds/draw-list summaries.
- **The standalone renderer repository** (#3). The host, the render pipeline
  (GBuffer → lighting → UI → final), the scene and resource managers, the renderer-coupled test suite
  with its `GraphicsTestEnv` fixture, and one app — `helloVulkan`, with `helloVulkanRG` folded into it —
  moved out of Muyo. The libraries `muyo_rg` and `muyo_device` are consumed as the `thirdparty/Muyo`
  submodule plus `add_subdirectory`; `-DMUYO_SOURCE_DIR=<path>` builds against a Muyo worktree instead.
- **The shader corpus and the sample assets** (#7). 59 shader files (7 GLSL, 17 `.slang`,
  20 `.heap.slang`, 15 shared headers) compile through a top-level-only `Shaders` target to 44 `.spv`
  in `<build>/shaders`, the working-directory-relative path the app and the suite load; 165 asset files
  copy beside the binaries. `docs/Capture.md` carries the RenderDoc recipes that moved with the app.
- **A `DebugUIOverlay` regression case** (#10). Constructs the overlay on the device fixture and checks
  the font texture and the atlas tex id; with `IMGUI_USER_CONFIG` missing from `muyo_renderer` it aborts
  on the same `imgui.h` assertion the app died on.
- **This changelog**, seeded by the 2026-11-26 post-split sync audit.

### Changed

- **Submodules moved to their latest configured upstream revisions, with the tinygltf v3 and
  tinyobjloader C11 migrations** (#1, #21). `ImGuizmo` (`5b473bc`), `Muyo` (`277064a`), `imgui`
  (`b8287e7`), `meshoptimizer` (`f2b5da2`), `stb` (`2186693`), `tinygltf` (`04c616e`, v3.1.0-69) and
  `tinyobjloader` (`bafe587`) now point at the latest commits on their configured remote branches;
  `glfw`, `glm` and `imnodes` were already there, and nested submodules stay at the revisions their
  parent repositories pin.
  - **Muyo:** the renderer implements `IGraphImage::GetImageSampleCount()` on `ImageResource` and
    follows `VertexInputLayout::binding` becoming `bindings`; the latest Muyo also needs a modern
    Vulkan SDK (1.4.363 verified), because its descriptor-heap and maintenance-10 code uses
    definitions missing from older system headers.
  - **tinygltf v3:** the C++ v2 implementation is replaced by the C API in `tiny_gltf_v3.{c,h}`,
    compiled as C11 with `TINYGLTF3_ENABLE_FS` so external buffers resolve through the default
    filesystem callbacks. `SceneImporter` and `MeshletCompiler` now consume `tg3_model` POD arrays,
    node light indices, linear attribute lookup and `tg3_error_stack` messages; images remain
    metadata-only because the renderer decodes texture pixels itself. `tinygltf_impl.cpp` is deleted,
    and the short-buffer importer test now asserts v3's earlier accessor-range parse error.
  - **tinyobjloader:** the build compiles the C11 `tiny_obj_c.c` + `tobj_tess.c` sources instead of the
    removed C++ `tiny_obj_loader.cc`; the importer's unused legacy header include is gone.
- **Muyo moved from `d636ee7` to `5c32a7f` (11 commits): runtime RT tiers, root-data acceleration
  structures and mesh-shader pipelines.** The range lands Muyo M1 (#397), M2 timings (#197), M3 reduced
  (#407), M4 (#398), M5 (#399), M6 phase-3 minimum (#400), M9 (#401), M12a/M12b (#404) and G1 (#406).
  Consumer-visible changes and the renderer adaptation:
  - **M4 (#398):** ray query, acceleration structures and the RT pipeline are runtime tiers;
    `FEATURE_RAY_TRACING` no longer gates the Muyo libraries. The renderer keeps the option for its own
    app and suite: CMake now applies the definition to `muyo_renderer`, `helloVulkan` and `tests` (the
    library's vertex/index buffers add the BDA/AS-build-input usage and the upload ordering only in an RT
    build), `helloVulkan` requests the RT extensions and lets `CreateDevice` enable their primary
    features (the pre-`CreateDevice` `IsRayTracingSupported()` check is gone), and `DescriptorHeapService`'s
    direct-AS case is gated by runtime tier support rather than the build flag.
  - **M5/M6 (#399/#400):** `AccelerationStructure` implements the new
    `IGraphAccelerationStructure::GetBackingBufferUsage()` from its BVH buffer. The RT graph ray-generation
    shader and the B0 descriptor-heap probe carry the TLAS as a root-data device address and convert it
    with `OpConvertUToAccelerationStructureKHR` instead of loading a heap AS descriptor. The five RT heap
    graph cases and the B0 probe now run on the 16-byte-AS RADV row instead of skipping. Barrier-helper
    tests follow Muyo's queue-dependent AS read stages and the mesh+task node-shape error wording.
  - M1 mesh-shader pipelines, M2 GPU timing, M12 subresource ranges and G1 reversed-Z depth clears are
    additive in Muyo; the renderer does not consume them yet (tracked by #34/#32/#30 and later work).
- **Per-submesh transparency and texture implementation ownership** (#29). The draw-list builder now
  classifies a geometry node from the materials on its submeshes instead of a node-level flag: a node
  with both opaque and transparent primitives appears in both lists and its opaque half still draws,
  while the G-buffer pass skips transparent submeshes. Base Sponza's `master_material` (27 opaque
  primitives plus one BLEND decal) and the Trees nodes keep their opaque primitives. The single
  tinygltf/stb implementation TUs moved to `src/ThirdParty/` and compile into a `muyo_gltf_support`
  library shared by the renderer and the asset compiler; external image decoding is disabled there so
  importers do not decode every image a second time.
- **Muyo moved from `11cb344` to `d636ee7` (22 commits), and the consumer to the injected device/allocator
  API** (Muyo #324, tracked by Muyo #383). `muyo_device` no longer has a process-wide `VkRenderDevice` or
  `VkMemoryAllocator`: `helloVulkan` and `GraphicsTestEnv` own one of each, construct
  `VkGraphResourceAllocator(device, allocator)` directly, and publish the device and memory allocator
  through the new `src/RenderDeviceHandles.h` for the renderer's resource managers (the fixture also
  publishes its graph allocator for the test helpers). The explicit
  `setDebugUtilsObjectName(device, instance, ...)` overload replaces the singleton one. Graph buffer
  declarations use the VMA-free `GraphMemoryUsage` vocabulary (Muyo #293), `BufferResource` maps its VMA
  usage for `IGraphBuffer`, and the app's imported resources and `RenderPipelineFrameResources` are
  mutable because `ImportResource` and `ResolveResource` now are (Muyo #341). The suite's host-written
  transient case asserts Muyo #366's unshared rule instead of the old aliasing expectation. The remaining
  changes in the range (PSODesc validation, freed-handle contracts, the removed unused pipeline builders,
  restored library-side coverage) need no consumer code.
- **`helloVulkan` split into per-pass files and a render pipeline** (#27). The four graph nodes
  (GBUFFER, LIGHTING, UI, Final) moved out of `src/app/helloVulkan.cpp` into `src/app/Passes/`,
  one file each; `src/app/RenderPipeline.{h,cpp}` assembles them — the graph-only scene buffers,
  the imports, the pass registration and the dependency edges — and the app keeps the
  window/device/scene/camera/overlay shell and the frame loop. `src/app/GraphResourceNames.h`
  holds the shared resource handles and node names so the split files cannot drift on a spelling.
  Behaviour-neutral: the declarations, shaders, pipeline state, push blocks and error messages
  are unchanged, and the headless suite still declares its own equivalents.

### Removed

- **The legacy descriptor-set/pool scaffolding** (#24). `DescriptorManager` (220 + 555 lines),
  `Material::m_descriptorSet` / `GetDescriptorSet()` / `AllocateDescriptorSet()` with both call
  sites, the pool/layout create+destroy steps in `GraphicsTestEnv` (and its two teardown flags)
  and `helloVulkan`, and dead `DescriptorManager.h` includes. Nothing bound the sets it
  allocated — the only consumer was a non-null check in `SceneImporter` — since the live
  material path is the descriptor heap's material buffer + texture table. Behaviour-neutral
  dead-code removal; the library side has had zero `vkCmdBindDescriptorSets` since B1.

### Fixed

- **Graph-owned image readbacks left the image in `TRANSFER_SRC_OPTIMAL`** (found in #55 review on a
  dedicated-compute-family device). Muyo M11 preserves the layout the graph left an image in across
  executions, so an out-of-graph readback between two `Execute()` calls made the next execution
  assume `COLOR_ATTACHMENT_OPTIMAL` while the image was still `TRANSFER_SRC_OPTIMAL`
  (`VUID-vkCmdDraw-None-09600` in `executing the same builder twice`). All immediate test readback
  helpers now transition the image back to the caller-stated layout after the copy, covering the
  builder, GBuffer/lighting, FINAL, ray-tracing and meshlet-visibility readbacks.
- **Windows Debug crash: `ParseMeshPackage` wrote past `meshletTriangles`** (found while fixing the
  Windows build; no issue number yet). `meshopt_decodeMeshlet` documents its triangle destination as
  `align(triangleCount * 3, 4)` bytes and writes its tail in 32-bit units; the parser allocated exactly
  `meshletTriangleCount * 3` bytes, so a stream whose byte count was not a multiple of four (five
  1-triangle meshlets = 15 bytes) overran the vector by one byte. Linux CI never saw it; the MSVC debug
  heap reported "HEAP CORRUPTION DETECTED" on `MeshPackage` destruction and aborted every
  `[MeshletVisibility]` run that parsed such a package. The decode now runs with three bytes of slack
  and trims back to the exact size, so the range checks still see the real byte count.
- **Mixed opaque/transparent glTF meshes silently lost their opaque primitives** (#29). The importer
  marked a whole geometry node transparent when one primitive used a BLEND material, and the G-buffer
  pass only draws opaque nodes; Sponza Base's `master_material` would have disappeared. The draw lists
  now follow each submesh's material and the G-buffer pass filters transparent submeshes, with a
  regression case in `RenderGraphBuilderTest.cpp` that also covers the per-submesh material index.
- **Debug `helloVulkan` aborted before its first frame** (#8, fixed in #10).
  `IMGUI_USER_CONFIG="ImGuiUserConfig.h"` was set on `imgui` and `tests` only; the config changes
  inline definitions in `imgui.h`, so the 12 other translation units that include it disagreed about
  `ImTextureID_Invalid` and the font-atlas `SetTexID` assert fired. The define now reaches every imgui
  consumer: `muyo_renderer` PUBLIC (its public headers include `imgui.h`), `imguizmo` and `imnodes`
  PRIVATE with the `src/` include path. Introduced by #3's squash, which restored two of the six
  define lines Muyo had.
- **The plain `.slang` rule did not rebuild on a shared-header edit** (#9, fixed in #11). Its `DEPENDS`
  named only the source file, so `forward.vert.slang`, `testWorldPos.vert.slang`,
  `prepareDrawCmdBuffer.comp.slang` and `testPrimary.rgen.slang` stayed stale after a header-only
  change while the 27 modules around them regenerated. The rule now depends on the shared-header glob,
  like the GLSL and heap rules; the compile commands and the 44 outputs are unchanged. Inherited from
  Muyo's `#`-commented `DEPENDS` line.
