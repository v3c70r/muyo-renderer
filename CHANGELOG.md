# Changelog

All notable changes to `muyo-renderer` are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). The process contract is the Muyo
repository's `AGENTS.md` (this repository has no copy). A change to a guarantee the library's
`docs/Consumers.md` names is owned by the library's changelog; this one records the consumer's move
when such a change lands, and the renderer's own changes.

## [0.1.0] - unreleased

### Added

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
