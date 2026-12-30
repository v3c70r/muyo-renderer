# muyo-renderer

The Muyo render pipeline and host, built on the [`muyo_rg`](https://github.com/v3c70r/Muyo) render
graph and `muyo_device` device libraries.

This repository is the consumer side of the Muyo library boundary: it owns the render pipeline
(GBuffer → lighting → UI → final), the window/present host, the scene and resource managers, the
renderer's asset loading, and — since the shader move in #318 — the Slang/GLSL sources and the sample
scenes. It contains no library code — `muyo_rg` and `muyo_device` stay in the Muyo repository, and
this repository consumes them as a submodule.

## Building

```sh
git submodule update --init --recursive
cmake -S . -B build
cmake --build build
```

Pass `-DMUYO_SOURCE_DIR=<path>` to build against a Muyo worktree instead of the submodule.

The app and the tests need a recent Vulkan SDK on the environment (source `<sdk>/setup-env.sh`),
because this repository now owns the shader build: `glslangValidator` and `slangc` come from its
`Bin` directory, and the SDK also supplies the validation layer and loader. The current Muyo
descriptor-heap path needs headers from a modern SDK (1.4.363 or newer worked here); older system
headers lack `VK_EXT_descriptor_heap` and `VK_KHR_maintenance10` definitions.

On a Linux machine without Wayland development packages the GLFW configure needs the X11 path:

```sh
cmake -S . -B build -DGLFW_BUILD_WAYLAND=OFF
```

The X11 backend needs `libxrandr-dev`, `libxinerama-dev`, `libxcursor-dev` and `libxi-dev`.

The submodules track their configured upstream branches. The renderer targets the current mainlines
of the two loaders: tinygltf v3's C API (`tiny_gltf_v3.h`/`tiny_gltf_v3.c`) and tinyobjloader's C11
loader (`tiny_obj_c.h`/`tiny_obj_c.c`); their former C++ headers are no longer used. The API
migrations tracked as [#1](https://github.com/v3c70r/muyo-renderer/issues/1) and
[#21](https://github.com/v3c70r/muyo-renderer/issues/21) are therefore complete.

## Host-owned device

Muyo no longer provides a process-wide `VkRenderDevice` or `VkMemoryAllocator`. A host that embeds
`muyo_renderer` owns both, constructs `Muyo::VkGraphResourceAllocator(device, allocator)`, and publishes
the device and memory allocator through [`src/RenderDeviceHandles.h`](src/RenderDeviceHandles.h) for the
renderer's resource managers and helpers; the graph services themselves take the device and graph
allocator by construction. `src/app/helloVulkan.cpp` and `src/tests/GraphicsTestEnv.h` are the two working
examples.

## Scene assets

The Sponza core scene (base, Ivy, Curtains, Trees) is fetched hash-verified into the git-ignored
`.cache/assets/`, and the offline `muyo_assetc` target compiles its primitives into versioned meshlet
packages with 64v/126t as the default profile. [`docs/AssetPipeline.md`](docs/AssetPipeline.md) has the
fetch/compile commands, measured core-scene fingerprint, the `helloVulkan` multi-scene import recipe,
the meshlet debug-path recipe, and the open alpha-mode/KTX2 items;
[`docs/MeshPackageFormat.md`](docs/MeshPackageFormat.md) is the package format reference.

```sh
python3 scripts/fetch_assets.py --group core
cmake --build build --target muyo_assetc
./build/muyo_assetc --inspect .cache/assets/compiled/sponza-base.muyomesh
```

`helloVulkan` consumes packages through the meshlet visibility debug path when `--meshlet-package` is
given (one package per scene file, in the same order). The debug resolve visualises meshlet, instance
and triangle ids shaded by reversed-Z depth; it does not yet do material lighting or alpha blending.
`AlphaMask` meshlets are cut-out layers: the visibility pass alpha-tests them in a second mesh+fragment
node (texture mask + cutoff, `discard` before the depth test) so failing texels fall through to the
geometry behind them — one mask per scene today, with a 1×1 opaque fallback in the app until materials
carry per-meshlet masks. The scene can also declare a dynamic position range and dynamic meshlets
(`UpdatePositions` / `UpdateNormals` / `UpdateMeshletBounds`), which the pass uploads with a COPY node
before the cull each frame. Packages are checked against the imported glTF's source hash, so a package
paired with the wrong scene file is rejected rather than drawn at that file's transforms.

```sh
./build/muyo_assetc assets/triangle/scene.gltf -o /tmp/triangle.muyomesh
cd build && ./helloVulkan assets/triangle/scene.gltf --meshlet-package /tmp/triangle.muyomesh
```

## Tests

```sh
cmake -S . -B build -DMUYO_SOURCE_DIR=<muyo-checkout>   # optional
cmake --build build --target tests Shaders
cd build && ./tests
```

`tests` is the renderer-coupled half of Muyo's old suite, moved here with the pipeline. It is
top-level only: Catch2 is fetched at configure time. The build compiles `shaders/` into the build
directory and copies `assets/` beside the binary. The suite creates a physical device, so run it on a
GPU; `[test device]` records what it ran on. Two `VUID-vkWaitForFences-pFences-parameter` lines on Unix
are expected — the fork case deliberately passes a bad pointer to observe the abort — and heap-path
cases skip on a device without `VK_EXT_descriptor_heap`.

The RT configuration is built with `-DFEATURE_RAY_TRACING=ON`. Since Muyo M4 the optional ray-query,
acceleration-structure and ray-tracing-pipeline tiers are runtime decisions; the app and the suite
request them at `CreateDevice`, and the RT heap graph cases and B0 probe pass the TLAS as a root-data
device address (Muyo M5), so they run on implementations whose acceleration-structure descriptor is
16 bytes.

The suite's `[MeshletVisibility]` cases exercise the GPU-driven meshlet path: `.muyomesh` package upload,
GPU frustum/cone culling, indirect mesh-shader rasterisation, a CPU reference for culling, IDs and
reversed-Z depth, the glTF-node to package join (source ids, source hash, world matrices, multi-primitive,
transparent omission and error cases), the per-execution camera provider with the debug resolve, alpha-tested
cut-out layering against an alpha-aware CPU reference (one and two layers, double-sided, no-cut-out
regression) and the per-frame dynamic streams (position/normals updates, dynamic meshlet bounds, copy-size
guard, static no-regression). Most
use a separate fixture that requests `VK_EXT_mesh_shader` and skip on a device without that tier; the
camera-conversion helper case needs no device and the loader cases use the default device fixture.
`helloVulkan` uses the same pass chain with `--meshlet-package`; its default (no package arguments)
remains the GBUFFER/LIGHTING path.

## Capture

See [`docs/Capture.md`](docs/Capture.md) for the RenderDoc capture recipe on a Wayland session and the
RenderDoc extension-filtering finding.

## Coding standard

The same as the Muyo repository — see `docs/CodingConventions.md`, `.clang-format` and `.clang-tidy`.
A change to the standard is proposed to both repositories.
