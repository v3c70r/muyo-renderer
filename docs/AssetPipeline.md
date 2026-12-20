# Asset pipeline: fetch, meshlet compiler, and Sponza import

Status: first offline slice implemented in the working tree, 2026-12-18. The meshlet package format
is documented in [`MeshPackageFormat.md`](MeshPackageFormat.md). This page covers how the data is
fetched, what the compiler produces, the measured core-scene fingerprint, how to load the core scene
in `helloVulkan`, and what is still deliberately missing.

`helloVulkan` does **not** yet consume `.muyomesh` packages in its shipping frame path; it still imports
glTF geometry for rendering. The renderer's first headless GPU meshlet path (`MeshletScene` /
`MeshletVisibilityPass`) does consume the packages, and its tests cover GPU culling and mesh-shader
visibility against CPU references; app/scene-node wiring is the next stacked slice. The measured core
scene below is the common reference for both paths.

## 1. What is in the tree

| Path | Purpose |
| --- | --- |
| [`scripts/manifests/intel_sponza.json`](../scripts/manifests/intel_sponza.json) | URLs, byte sizes, SHA-256s, extraction paths and notices for the Sponza packages |
| [`scripts/fetch_assets.py`](../scripts/fetch_assets.py) | Stdlib-only download, hash verify, select extraction and provenance writer |
| [`tools/muyo_assetc/`](../tools/muyo_assetc/) | Offline glTF/GLB → `.muyomesh` compiler and package inspector |
| [`src/Assets/`](../src/Assets/) | Versioned package format (`MeshPackage.*`, split into the `muyo_meshpackage` runtime loader) and offline meshlet compiler (`MeshletCompiler.*` in `muyo_assets`) |
| [`src/RenderResources/MeshletScene.*`](../src/RenderResources/) and [`MeshletVisibilityPass.*`](../src/RenderResources/) | Runtime package consumer and first headless GPU meshlet visibility pass; covered by `src/tests/MeshletVisibilityTests.cpp` |
| [`src/ThirdParty/`](../src/ThirdParty/) | The single tinygltf + stb implementation, shared by the renderer and the compiler |
| [`scripts/fingerprints/intel_sponza_core.json`](../scripts/fingerprints/intel_sponza_core.json) | Machine-readable measured fingerprint for the core scene |
| [`docs/MeshPackageFormat.md`](MeshPackageFormat.md) | Package layout, flags, hashing, compression and rejection contract |

The fetched assets and compiled packages live under `.cache/`, which is git-ignored. No scene binaries,
textures or packages are committed.

## 2. Fetching the core scene

The manifest currently covers **Sponza base, Ivy, Curtains, Trees and Candles**; the core group is
base + the three add-ons. The archive sizes are 3.99 GB (base), 1.38 GB (Ivy), 0.79 GB (Curtains),
0.95 GB (Trees) and 3.19 GB (Candles). The core group downloads about 7.1 GB and extracts about
2.78 GiB (glTF + binary + referenced images + credits); Candles adds about 3.19 GB of download and is
not extracted by the core group.

```sh
python3 scripts/fetch_assets.py --group core
# offline / cached archives; --force re-extracts
python3 scripts/fetch_assets.py --group core --offline
```

- The script prefers an existing archive in `.cache/assets/downloads/<file>`; if absent it checks
  `~/Downloads/<file>` before downloading. That is how the existing `main_sponza.zip` was seeded.
- Every archive is checked against the manifest size and SHA-256 before extraction. Failures name the
  package and expected/actual digest.
- Extraction keeps only the glTF, its referenced buffers and images, and the package's
  `credits_license.txt`. The per-package notice is copied into the extracted directory; `.cache/` is
  not redistributable without it.
- Provenance for the extracted packages is written to `.cache/assets/intel_sponza/provenance.json`.
- Output is deterministic for a given manifest and archive set: same files, same paths, same hashes.

Candles is present in the `lighting` group (base + Candles) but was not extracted in this pass. The
lighting variant is still pending its own render/import run. Knight, Jungle Ruins and the material lab
are not in the Sponza manifest:

| Asset | Why it is not in this fetch | Prerequisite |
| --- | --- | --- |
| Animated Knight | Ships as Maya/ABC/FBX/USD, no glTF | Blender/Assimp/FBX-USD conversion and a glTF package; phase 4 |
| Jungle Ruins | ~4 GB, USD/Blender, no glTF, >1 T tris and millions of instances | Cluster LOD/virtual geometry, residency and streaming; phase 4+ |
| Material lab | Must be authored for skin/hair/BRDF validation | Custom scene authoring; phase 2/5 |

## 3. Measured core-scene fingerprint

Measured on 2026-12-18 from the fetched source files and packages compiled with the default profile
**64 vertices / 126 triangles, Flex, optimize level 3**. The machine-readable record, including package
SHA-256s and compiler content/source hashes, is
[`scripts/fingerprints/intel_sponza_core.json`](../scripts/fingerprints/intel_sponza_core.json).

| Scene | glTF nodes | glTF meshes | Primitives | Triangles | Position entries | Materials (opaque/blend/mask) | Double-sided | Images | Lights |
| --- | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: | ---: |
| Sponza base | 155 | 115 | 405 | 3,747,018 | 2,049,137 | 27 / 1 / 0 | 2 | 72 | 24 |
| Ivy | 2 | 2 | 2 | 5,065,558 | 3,268,629 | 2 / 0 / 0 | 2 | 3 | 0 |
| Curtains | 17 | 17 | 43 | 1,997,366 | 1,059,862 | 4 / 0 / 0 | 4 | 8 | 0 |
| Trees | 5 | 4 | 4 | 2,023,747 | 1,714,610 | 2 / 1 / 0 | 3 | 4 | 0 |
| **Core total** | **179** | **138** | **454** | **12,833,689** | **8,092,238** | **35 / 2 / 0** | **11** | **87** | **24** |

`Position entries` is the total `POSITION` accessor count over primitives, which is the decoded package
vertex count (vertices are appended per primitive and include unreferenced entries); it is not a unique
vertex count. `Materials` and `Images` count per-package entries, so `metal_door` and its textures
appear in both base and Curtains.

| Package | Bytes | Meshlets | Meshlet vertices | Package SHA-256 |
| --- | ---: | ---: | ---: | --- |
| `sponza-base.muyomesh` | 96,999,184 | 41,370 | 2,609,387 | `2f9a6a142e88ad2362e172d07b1df572a45fc5147bdfe9eb113eab8a929669b6` |
| `ivy.muyomesh` | 118,195,872 | 60,458 | 3,805,537 | `487a80c0152eb90682dbd00d95f280e35c256cfdaac9d4d9081585f16e69c682` |
| `curtains.muyomesh` | 48,278,304 | 21,507 | 1,366,834 | `1701243f96b7ede76be0a27d0ef4472560168f60ef73ced888663cb9316362a6` |
| `trees.muyomesh` | 67,879,488 | 28,454 | 1,754,202 | `a5dbd9e7de60c1b9cd5ebcfe60bb23d2dd2b11b36c267ea260b175e641564c0c` |
| **Total** | **331,352,848** | **151,789** | **9,535,960** | |

The package total is 25.8 bytes per source triangle including vertices, indices, per-meshlet records,
bounds and codecs. The plan's previous "roughly 12 M triangles" is replaced by the measured
**12,833,689** triangles; the 454 primitive records became 454 compiled meshes.

### 3.1 Alpha-mode finding (affects #29)

**No core input contains an `alphaMode: "MASK"` material.** The modes are:

- base: `dirt_decal` is `BLEND`; the other 27 materials are `OPAQUE`. It is used by three decal meshes
  and one primitive of the 28-primitive `master_material` mesh.
- Trees: `LeafSpring` is `BLEND`; `Bark` and `SmallBranches` are `OPAQUE`.
- Ivy is `OPAQUE` (dense full geometry), and Curtains is `OPAQUE`.

The source textures make the cases distinguishable:

- `Cypress_LF01_Spring_BaseColor.png` (4096², RGBA8): **93.6% of pixels are alpha 0, 6.2% are alpha 255,
  and 0.1% are intermediate**. This is cutout-card data; a derived override to `MASK` with cutoff
  around 0.5 (keeping `doubleSided`) is a defensible content fix and would preserve those cards.
- `dirt_decal_01_..._Opacity.png` (4096²): alpha spans **all 256 values** (15.2% zero, 5.8% full, the
  rest distributed across the range). It is a soft decal and genuinely belongs in a blend pass; turning
  it into MASK would destroy it.

So the fetched "foliage" is either full geometry (Ivy) or authored as alpha-blended cards (Trees), not
alpha-masked cards. Issue #29's acceptance that the core scene exercises MASK cannot be validated from
these files as-is. Before the alpha-test path is called complete, the project needs one of:

1. an explicit **derived scene/material override** treating `LeafSpring` as `MASK` (and a cutoff of
   0.5, keeping `doubleSided`), with the original files and notice retained for provenance; this is
   the recommended route for the cutout leaves while `dirt_decal` waits for a blend pass; or
2. a real **transparency pass** that consumes `BLEND` submeshes and sorts/blends them; or
3. a different vendor/package that actually authors foliage as `MASK`.

The package format already records `AlphaMask`/`AlphaBlend` per meshlet, so the data side does not
need a format change for either route. The current runtime importer rejects `MASK` outright and does
not draw transparent submeshes; see §5.

## 4. Compiling meshlet packages

The tool is built when the project is configured top-level (not linked into `helloVulkan` or the
embedded renderer):

```sh
cmake -S . -B build -DMUYO_SOURCE_DIR=<muyo-checkout>
cmake --build build --target muyo_assetc
```

Compile the four core packages (all paths relative to the repository root):

```sh
mkdir -p .cache/assets/compiled
B=build
S=.cache/assets/intel_sponza
$B/muyo_assetc $S/main_sponza/NewSponza_Main_glTF_003.gltf \
    -o .cache/assets/compiled/sponza-base.muyomesh \
    --notice $S/main_sponza/credits_license.txt
$B/muyo_assetc $S/pkg_b_ivy/NewSponza_IvyGrowth_glTF.gltf \
    -o .cache/assets/compiled/ivy.muyomesh --notice $S/pkg_b_ivy/credits_license.txt
$B/muyo_assetc $S/pkg_a_curtains/NewSponza_Curtains_glTF.gltf \
    -o .cache/assets/compiled/curtains.muyomesh --notice $S/pkg_a_curtains/credits_license.txt
$B/muyo_assetc $S/pkg_c_trees/NewSponza_CypressTree_glTF.gltf \
    -o .cache/assets/compiled/trees.muyomesh --notice $S/pkg_c_trees/credits_license.txt
```

`--notice` writes `<output>.NOTICE`, the CC-BY attribution sidecar for the derived package; keep it
with any redistributed `.muyomesh`. The default compile is 64v/126t, Flex, optimize level 3. Other
profiles and modes are supported without rebuilding:

```sh
# 32v/32t, 64v/64t, 128v/256t
$B/muyo_assetc <scene.gltf> -o out.muyomesh --meshlet-vertices 32 --meshlet-triangles 32
# Spatial partition with the same profile
$B/muyo_assetc <scene.gltf> -o out.muyomesh --meshlet-mode spatial
```

Validate a package without recompiling it; this runs the full loader (header, hash, section layout,
decode and structural checks):

```sh
$B/muyo_assetc --inspect .cache/assets/compiled/sponza-base.muyomesh
```

The `--inspect` output prints format/tool version, content hash, profile, builder mode, optimize level,
counts and source hash. All four packages above pass it.

### 4.1 What the compiler does

- Reads ASCII `.gltf` or `.glb`; all meshes/primitives/scene content are ignored for geometry purposes
  except mesh primitives, materials and alpha/double-sided flags.
- Supports triangle lists only; indexed or non-indexed; arbitrary bufferView `byteStride`; uint8/uint16/
  uint32 indices; `POSITION`, `NORMAL`, optional `TANGENT`, `COLOR_0`, `TEXCOORD_0`, `TEXCOORD_1`.
  Missing `TANGENT`/UVs are zero-filled; missing `COLOR_0` is opaque white. Missing `POSITION`/
  `NORMAL`, sparse accessors, morph targets, non-triangle modes and out-of-range indices are rejected
  with the glTF mesh/primitive named.
- Appends every primitive's vertices to the global stream, builds meshlets with
  `meshopt_buildMeshletsFlex` or `meshopt_buildMeshletsSpatial`, optimizes with
  `meshopt_optimizeMeshletLevel`, computes bounds/cones with `meshopt_computeMeshletBounds`, and stores
  all meshlets in one flat array with per-mesh ranges. A meshlet belongs to exactly one primitive, so
  it never crosses a material boundary.
- Sets mesh/meshlet flags from the glTF material (`DoubleSided`, `AlphaMask`, `AlphaBlend`). No
  material conversion or reordering happens.
- Rejects any partition that does not account for every source triangle exactly once.
- Is byte-deterministic for fixed input and options; the tests compile twice and compare serialized
  bytes.

### 4.2 Format and tests

[`MeshPackageFormat.md`](MeshPackageFormat.md) is the format reference. The offline suite in
[`src/tests/AssetCompilerTests.cpp`](../src/tests/AssetCompilerTests.cpp) covers:

- triangle partition exactly once per meshlet, bounding spheres containing their vertices, mesh AABB,
  and normal-cone axis/cutoff validity;
- profiles 32/32, 64/64, 64/126, 128/256; Flex and Spatial builder settings recorded;
- meshlet/material flag propagation and per-mesh material ranges;
- interleaved `byteStride` accessors, tangents, normalized `COLOR_0`, two UV sets, missing attributes;
- GLB input;
- determinism, save/load round trip, codec decode;
- bad magic/version/content hash/truncation and named loader errors;
- out-of-range profiles and malformed source diagnostics.

The CPU-side mip-chain tests live in
[`src/tests/TextureMipsTests.cpp`](../src/tests/TextureMipsTests.cpp) (see §5).

## 5. Loading the core scene in `helloVulkan`

The runtime importer gained multi-file scene loading and a texture budget knob so the fetched assets can
be brought up on the 680M today, before KTX2/BCn lands:

```sh
# run from the build directory so assets/ (shaders, default textures) resolves
B=build
S=<repo>/.cache/assets/intel_sponza
DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json \
  $B/helloVulkan \
    $S/main_sponza/NewSponza_Main_glTF_003.gltf \
    $S/pkg_b_ivy/NewSponza_IvyGrowth_glTF.gltf \
    $S/pkg_a_curtains/NewSponza_Curtains_glTF.gltf \
    $S/pkg_c_trees/NewSponza_CypressTree_glTF.gltf \
    --max-texture-size 1024 --sun-intensity 20 \
    --camera -8.807,1.592,-0.858,-3.004,2.762,0.237
```

- Every scene positional argument is imported as a separate scene in one shared world; scene keys
  are made unique even though all four glTF scene names are empty. One combined mesh upload follows all
  imports. The camera frames the union of all scene bounds unless `--camera` is given.
- Sponza Base's 24 glTF lights all ship at **intensity 0**, and the path is direct-lighting only
  (the lighting shader has no IBL/ambient). Without an override the scene renders black. `--sun-intensity`
  replaces the directional light's intensity for preview only; it is not the final lighting model and
  does not alter the glTF. `--camera` takes `eyeX,eyeY,eyeZ,targetX,targetY,targetZ`; the example above
  is the transform of the scene's own `PhysCamera001` node (camera import is not implemented yet).
- Measured on the RDNA2 host (Release, `--max-texture-size 1024`, pinned SDK 1.4.363, RADV
  REMBRANDT): base alone imported in **35.16 s** (78 textures, 28 materials, 112 opaque draw nodes,
  4 nodes with a transparent submesh, 24 lights); the four-file core imported in **45.29 s** (4 scenes,
  90 textures, 36 materials, 133 opaque draw nodes, 6 nodes with a transparent submesh, 24 lights).
  Texture counts include the six shared default-material images. The core's `metal_door` exists in
  both base and Curtains; the importer keys materials by name, so Curtains' definition is collapsed
  into base's (36 rather than 37) and its three duplicate images are not loaded a second time. The two
  definitions differ only in `doubleSided`, which has no effect while the G-buffer cull mode is NONE;
  a shared core scene needs a name-qualified or explicit merge rule before culling/RT rely on it.
- `--max-texture-size N` reduces each material texture to fit N on both axes before generating a full
  mip chain. At 1024, the base's 72 source images would occupy roughly 0.4 GiB for the mipmapped set
  instead of ~4.5 GiB for 4K single-level RGBA8. The reduction happens on the CPU after decode; peak
  CPU decode memory is unchanged. This is a **reduced profile**, not the KTX2/BCn target.
- Material textures now have full mip chains and are sampled with implicit derivatives (`Sample`)
  through the material heap sampler (`maxLod = VK_LOD_CLAMP_NONE`); UI and full-screen samples stay at
  LOD 0. Default textures and the environment HDR also get mips because they use the image-file path;
  raw-pixel textures (`LoadPixels`, including the UI font) remain one level.
- TinyGLTF external image decoding is disabled for the shared implementation (both consumers locate
  images themselves), removing the duplicate full-resolution decode at import.
- Transparent submeshes are now classified from their materials rather than a node-level flag:
  `GatherDrawLists` puts a node in the opaque list if any of its submeshes is opaque and in the
  transparent list if any is transparent. The G-buffer pass draws only the opaque submeshes. This
  matters for base Sponza: `master_material` has 27 opaque primitives plus one `dirt_decal` BLEND
  primitive; the old node flag would have removed all 28. The same rule keeps the opaque Bark and
  SmallBranches primitives of each tree and skips only its BLEND leaf cards.
- The core scene was rendered on the RDNA2 host at 1920×1080 with the four files, the preview camera
  from `PhysCamera001`, sun intensity 20 and a 1024 texture cap; a frame is saved under
  `.cache/screenshots/sponza-core-import.png` (git-ignored). It shows the textured base interior with
  Ivy/Curtains/Trees nodes present, the debug overlay, and the direct-lighting-only appearance
  (no ambient/IBL, hard contrast, missing leaf cards). The screenshot is evidence of import and
  resource binding, not a material/lighting quality reference.

### 5.1 What is still missing (and is not claimed as done)

| Area | Current state | Required for the stated delivery |
| --- | --- | --- |
| Mesh-shader consumption | `helloVulkan` renders glTF geometry. Muyo M1 landed mesh-shader graph pipelines in `5c32a7f`; the renderer's `MeshletScene` / `MeshletVisibilityPass` now consume `.muyomesh` in headless GPU tests (culling + mesh-shader visibility), but the app does not use the path yet | Wire packages into the app's mesh/visibility path with debug resolve; Muyo M13 and tracker #34 remain |
| Alpha-mask testing | No imported material is `MASK`; `GLTFImporter` rejects `MASK`; no discard shader | Resolve the Trees `LeafSpring` BLEND-vs-MASK question (§3.1) and add alpha-test/shader support (#29) |
| Transparency | `BLEND` submeshes are skipped by the G-buffer; no transparent pass | Transparent draw path + ordering/blending, or a derived material policy (#29) |
| KTX2/BCn | Not implemented; uncompressed RGBA8 with mips and `--max-texture-size` is the bring-up path | libktx v4.4.2/`toktx`, BCn transport, format-aware upload/sampling (#2/#30) |
| Lazy upload / VRAM budget | All textures upload eagerly at import; no resident set or high-water counters | Deferred upload, explicit budget, fail/degrade reporting, benchmark records (#30/#32) |
| Runtime importer parity | ASCII glTF only; rejects `byteStride` it does not expect, ignores `TANGENT`/`COLOR_0`, `doubleSided` is a no-op, no GLB/embedded images, no glTF camera import | Same glTF feature set as the compiler (#29); camera or manifest camera paths |
| Material identity across scenes | Materials are keyed by glTF name; core `metal_door` in base and Curtains collapses to base's definition (textures identical, `doubleSided` differs) | Name-qualified key or explicit per-scene merge rule before culling/RT material flags are trusted |
| Tangent space | The G-buffer adds the normal-map sample to the vertex normal; no TBN | TBN shading path consuming the preserved tangents |
| Scene lights | GlTF lights import with authored intensity; base is all zero; Candles not extracted | Lighting variant/Candles import and the final light model |

The follow-up order matters: the alpha-mode question and the KTX2/mip/VRAM target are prerequisite
decisions for calling the Sponza delivery complete. The geometry package path is unblocked on the Muyo side
(M1 landed) and has a headless GPU visibility slice in the renderer, but still needs app/scene-node wiring
and debug resolve (#34). The offline package and fingerprints above are usable for both.

## 6. Verification (RDNA2 host; asset slice 2026-12-18, Muyo sync and meshlet slice 2026-12-20)

- **Build:** Debug and Release configure/build against Vulkan SDK 1.4.363.0 in both the default and
  `-DFEATURE_RAY_TRACING=ON` configurations (`helloVulkan`, `muyo_assetc`, `tests`, `Shaders`), including
  the new `muyo_meshpackage` runtime loader and meshlet shaders; no new warnings in changed sources. Muyo
  is pinned at `5c32a7f` since 2026-12-20.
- **Offline packages:** all four core packages pass `muyo_assetc --inspect` (header, content hash,
  section layout, codecs and structural validation). The compile itself rejects a triangle partition
  that does not account for every source triangle exactly once. A second compile of base Sponza with
  the current tool produced a byte-identical 96,999,184-byte package (same SHA-256
  `2f9a6a14…69b6`); reported package hashes are in `scripts/fingerprints/intel_sponza_core.json`.
- **Full GPU suite after the meshlet visibility slice:** `./tests` on RADV REMBRANDT (Radeon 680M, Vulkan
  1.4.363, Mesa 26.3.1, `VK_EXT_descriptor_heap` enabled, dedicated compute family):
  - Debug default: **151 cases / 151 passed, 39,982 assertions**; Release default: **151 / 151,
    39,982 assertions**;
  - Debug with `-DFEATURE_RAY_TRACING=ON`: **157 cases / 157 passed, 40,092 assertions**; Release RT:
    **157 / 157, 40,092 assertions**.
  - No case skips on this device. The `[MeshletVisibility]` subset is **10 cases / 133 assertions**; the
    `[RayTracing]` subset remains 5 cases / 109 assertions and the B0 root-data probe 1 case / 1 assertion.
  - The debug callback intentionally triggers the one expected `VUID-vkWaitForFences-pFences-parameter`
    validation error; no other validation error was reported. This includes the `[AssetCompiler]`,
    `[TextureMips]`, `[Scene]`, `[RayTracing]`, `[DescriptorHeap]` and `[MeshletVisibility]` cases.
- **Meshlet visibility slice (headless, Muyo M1):** the ten `[MeshletVisibility]` cases exercise
  `MeshletScene` + `MeshletVisibilityPass` on RDNA2:
  - GPU culling matches the CPU reference for a front camera (frustum rejects far-side triangles and
    keeps both origin copies), a camera behind the plane (normal-cone culling rejects the single-sided
    copy and keeps the double-sided copy), a camera looking away (count 0, all pixels left at the
    background sentinel, depth 0), a side camera, a translated instance and the all-visible case at
    command capacity (5/5 candidates).
  - Affine-transform handling is conservative and matches the CPU reference: orthogonal axes use the
    largest column length for the sphere and shears use the Frobenius bound; the normal cone is tested
    only for similarity transforms, with its axis transformed by the adjugate so a reflected instance
    flips geometric facing. Front/rear cameras over identity, non-uniform-scale, mirrored-X and sheared
    instances produce the expected visible sets (3/4 each); non-similarity instances skip cone culling.
  - IDs and depth match a CPU rasterizer at 64×64 on every non-edge pixel: 3,710 checked pixels in the
    synthetic two-meshlet/non-identity-instance case (514 geometry, 3,196 background; zero ID, topology
    or depth mismatches), 3,173 checked pixels in the `assets/triangle/scene.gltf` compiler-produced
    package case (415 geometry, 2,758 background; 3 meshlets of 40 vertices / 20 triangles each; zero
    mismatches), 1,838 checked pixels for a 64-vertex / 98-triangle profile meshlet (990 geometry, 848
    background; all workgroup loop iterations exercised; zero mismatches) and 3,824 checked pixels when
    two packages compose in one scene (288 geometry, 3,536 background; zero mismatches).
  - An empty candidate list submits no draw and leaves the sentinel/depth clear; reusing one builder
    for two executions keeps the draw count at 1 and reproduces the same draw data, proving the GPU
    count reset and pipeline/cache reuse. Package validation rejects an oversized profile and a package
    whose meshlet table is not contiguous per mesh without mutating the scene; upload freezes the scene
    against further package/instance addition and a second upload. The pass submits one indirect
    mesh-task draw and performs no GPU-to-CPU readback; readback is test-only.
  - The raster pipeline uses `CullMode::NONE`; the only facing decision in this slice is the whole-meshlet
    normal-cone test, so individual back-facing triangles of a surviving meshlet still rasterise.
- **Muyo `5c32a7f` sync only (before the meshlet slice):** Debug and Release default were **141 cases /
  141 passed, 39,849 assertions**; Debug and Release RT were **147 cases / 147 passed, 39,959
  assertions**. The five previously skipped RT heap/AS cases now executed through root-data TLAS
  addresses. The full RT build's device line reports `accelerationStructure=enabled
  rayTracingPipeline=enabled`; `testPrimary.rgen.heap.spv` and `heapProbe.rgen.heap.spv` carry
  `OpConvertUToAccelerationStructureKHR` and no acceleration-structure heap-descriptor path.
- **RT build sanity:** `helloVulkan` built with `-DFEATURE_RAY_TRACING=ON` ran for 20 s on the 680M with
  `accelerationStructure=enabled rayTracingPipeline=enabled`; `assets/mazda_mx-5_spot` imported
  (71 textures at the 512 cap), with no validation error. This verifies the runtime-tier request path,
  not a visual RT render; the meshlet slice is not wired into `helloVulkan` yet.
- **Visual import:** core scene rendered on the 680M at 1920×1080, 1024 texture cap, preview sun 20,
  `PhysCamera001` view; the captured frame is `.cache/screenshots/sponza-core-import.png`. This frame was
  captured on the 2026-12-18 asset slice (Muyo `d636ee7`); the Muyo sync and meshlet slice did not alter
  the app's asset import path or re-capture it. This is import and texture/geometry binding evidence; the
  scene is not yet visually complete (leaves and lighting).
- **Before the sync (Muyo `d636ee7`, asset-slice commit `3f27ba4`):** default 141 cases (140 passed,
  1 skipped) / 39,852 assertions; RT 147 cases (142 passed, 5 skipped) / 39,863 assertions. Muyo
  M4–M6 and the renderer migration remove those skips; the figures are retained for comparison.
- **Prior RDNA4 row (2026-12-18, pre-sync snapshot):** the tree at `3f27ba4` (Muyo `d636ee7`) was rebuilt
  and tested on `qgu-big-brain` GPU0 (Mesa 26.3.2, SDK/loader/VVL 1.4.363) in Debug and Release, default
  and RT, and passed the pre-sync rows (141 cases / 140 passed / 1 skipped; 147 / 142 passed / 5 skipped).
  That row predates M4–M6 and the meshlet slice; RDNA4 was not re-run for either. Details remain on Muyo
  [#408](https://github.com/v3c70r/Muyo/issues/408).
- **Not measured:** RDNA3 row, post-sync RDNA4 row, frame timing, VRAM high-water marks, KTX2 memory and
  sustained meshlet/culling performance; no performance numbers are claimed for them.
