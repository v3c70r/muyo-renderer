# Muyo requirements feasibility under the RADV RDNA2–RDNA4 matrix

**Status:** decision implemented, 2026-12-18; RDNA4 system-stack rebuild and test verification added
2026-12-18 evening. Checked against Muyo `d636ee7` (`muyo-renderer` `thirdparty/Muyo`) and `muyo-renderer`
`7c1be21`.
**Inputs:** [Muyo-Requirements.md](Muyo-Requirements.md) and
[GPU-Driven-Renderer-Plan.md](GPU-Driven-Renderer-Plan.md).
**Scope (decided 2026-12-18):** Linux/RADV on RDNA2, RDNA3 and RDNA4; RDNA4 GPU0 is the preferred performance
host and RDNA2/RDNA3 are correctness/validation rows. Windows is untested pending AMD Windows driver capability
(not permanently unsupported); NVIDIA is relaxed and outside current acceptance; AMDVLK is excluded by the heap
floor; RDNA3.5 has no hardware.
**What was changed in this pass:** the three planning documents were updated in the working tree (no commit), the
18 follow-up issues were created and added to the project board (Muyo
[#397](https://github.com/v3c70r/Muyo/issues/397)–[#408](https://github.com/v3c70r/Muyo/issues/408), renderer
[#29](https://github.com/v3c70r/muyo-renderer/issues/29)–[#34](https://github.com/v3c70r/muyo-renderer/issues/34)),
and anchor comments were posted on the existing issues. No repository source was changed. A 2026-12-18 evening
pass then rebuilt and tested a snapshot of the uncommitted renderer working tree on RDNA4 (system Mesa 26.3.2);
results are in §1.3 and on [#408](https://github.com/v3c70r/Muyo/issues/408). The issue map is in §9 and in the
requirements doc's Tracking section.
No feature has landed on `main` (`7c1be21`). As of 2026-12-18 the working tree contains in-progress work
(meshlet compiler/package, asset fetch, texture/mip/importer changes); a snapshot of that tree was built and
tested on RDNA4 on 2026-12-18 evening (§1.3), but it is not committed or landed.

## 0. Verdict

**Yes — the programme is achievable under the RADV RDNA2–RDNA4 matrix, and the 2026-12-18 decisions close the
scope questions the 2026-12-17 assessment left open.** Four things changed materially, and one earlier unknown
was de-risked on all three rows:

1. **NVIDIA-specific work leaves the critical path.** M3 cannot be completed as written without NVIDIA hardware
   (its root cause is on the NVIDIA driver/compiler side and is still only suspected); it is reduced to a RADV
   byte-exact probe plus a documented divergence ([#407](https://github.com/v3c70r/Muyo/issues/407)). M5 no
   longer needs an RTX 30 row; M9 collapses from a second binding tier to a written support-matrix decision
   ([#401](https://github.com/v3c70r/Muyo/issues/401)). The corresponding issues (#233, #262, #223, #238,
   renderer #18) become documented open NVIDIA rows, not release blockers. **#287** (RT-build allocator requires
   RT on the device) is **not** NVIDIA-specific and must still be fixed.
2. **M5's hard blocker has a proven path on all three RADV rows.** RADV reports a 16-byte acceleration-structure
   descriptor while Slang's descriptor-heap lowering uses an 8-byte stride, so the current direct heap AS path
   is rejected on RADV. Probes on RDNA2 (2026-12-17), RDNA3 and RDNA4 (2026-12-18) show that passing the TLAS
   device address through root data and converting it with `OpConvertUToAccelerationStructureKHR` — in normal
   and descriptor-heap-flagged, null-layout compute pipelines — returns the correct triangle hit with **0
   validation errors/warnings** on every row. This removes the AS-width dependency. What remains is graph
   integration, the RT-pipeline (`TraceRay`) variant, and a passing heap-AS RT row (none yet).
3. **RDNA3 and RDNA4 are now measured, and RDNA4 is the performance host.** RDNA3 is `qgu-mini-builder`
   (Radeon 740M / RADV PHOENIX2, measured, not review-only). RDNA4 is `qgu-big-brain` (2× AMD Radeon AI PRO
   R9700, GPU0 `0000:03:00.0` used, GPU1 busy and untouched); its system Mesa is now 26.3.2 with SDK/loader/VVL
   1.4.363, and a snapshot of the working tree was rebuilt and tested there on 2026-12-18 evening (§1.3).
   Performance sanity earlier measured ~611 GB/s copy and ~19.6 TFLOP/s simple FMA. RDNA2 (680M, RDNA2) and
   RDNA3 (740M, RDNA3) are both iGPUs and remain correctness/validation rows; RDNA4 is the discrete
   performance row. RDNA3.5 has no hardware; Windows is untested pending AMD Windows driver capability; AMDVLK
   is excluded by the heap floor; NVIDIA is relaxed.
4. **Alpha-mask and KTX2 are first-delivery scope.** The plan is not cut to clay/base Sponza: alpha-mask importer
   work, KTX2/BCn, full mip chains and VRAM/lazy upload move earlier, the scene fetch manifest is required, and
   M12a is pulled to P1 before mipmapped textures. That raises the phase-0/phase-1 renderer effort (below) and
   makes the first-delivery gate include the textured, alpha-masked core scene.

The first renderer delivery (phase 0 and phase 1, GPU-driven geometry) needs **M1 and M2**, plus the small
unlisted gap **G1**: the graph's depth clear is hard-coded to `1.0f`, which blocks the planned 32-bit reversed-Z
depth. M3 leaves the critical path. **M12a** is needed before KTX2/mip textures are sampled in the first
delivery. RT phases need M4 + M5 + M6-minimal; materials/AA need M7/M8/M13; scale/streaming need M10–M12.

**Effort.** **Full M1–M13** is roughly **105–185 engineer-days** of implementation (range across the estimates
below, with M6-minimal; full graph-owned M6 adds ≈8–14; review latency, CI and documentation overhead excluded).
That is a multi-month programme for one engineer, and the recommendation is **not** to gate the first renderer
delivery on all thirteen. Full P0 remains ≈**21–37 engineer-days** (M1 + M2 + reduced M3; G1's 1–2 days are
additional; the M1/M2 ranges include their renderer/toolchain and trace/documentation slices). The first
phase-0 slices are ≈**8–12 Muyo-side days** (M1/M2 first slices) plus G1 (1–2 days) and G3 with the first depth
consumer, plus ≈**18–28 renderer days** (previous 10–15 + importer 3–5 + KTX2/mips/VRAM 5–8 + assets 2–4).
Phase 1 is the larger half (≈**50–70 renderer days**; previous 40–60 + alpha-mask, add-ons and culling
consequences) and includes non-Muyo blockers (scene assets, importer, KTX2/memory, meshlet tooling, benchmark
mode). M12a and M13a are pulled earlier, and M6-minimal is the phase-3 scope.

## 1. Evidence base

Three RADV rows are measured, all on RADV / Vulkan 1.4.363 with SDK and validation layer 1.4.363; RDNA2 and
RDNA3 run Mesa 26.3.1 and RDNA4 was upgraded to system Mesa 26.3.2 for the 2026-12-18 evening rebuild/test
pass. The RDNA2 row was probed on 2026-12-17; the RDNA3 and RDNA4 rows on 2026-12-18. All three are Linux/RADV
only. No Windows, NVIDIA, RDNA3.5 or AMDVLK evidence is claimed.

### 1.1 RDNA2 host (`qgu-z13`), measured 2026-12-17 — correctness/validation row

| Item | Value |
| --- | --- |
| GPU | AMD Rembrandt Radeon 680M (RDNA2 iGPU, `1002:1681`), 5.30 GiB device-local (~4.86 GiB budget), 2.65 GiB host heap |
| Driver / API | RADV, Mesa 26.3.1 (kisak PPA), Vulkan 1.4.363; 232 device extensions; 16 cores / 14 GiB RAM |
| Toolchain | pinned SDK `/home/qgu/Tools/VulkanSDK/1.4.363.0` (`slangc` 2026.17, `spirv-val`), loader 1.4.363, VVL 1.4.363 |
| Enumeration | set `DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1`; otherwise the AMD implicit layer selects AMDVLK (no heap). AMDVLK local `rg_tests`: 27 passed / 24 skipped |
| Descriptor heap | `descriptorHeap=true`, `shaderUntypedPointers=true`; sampler/image/buffer/AS sizes **16/64/16/16**; `maxPushDataSize=256`; `maxResourceHeapSize=UINT64_MAX`; reserved ranges 0 |
| Mesh shaders | `VK_EXT_mesh_shader`, `meshShader`+`taskShader`; limits 256 output vertices / 256 primitives / 32 KiB output; `meshShaderQueries=false` |
| Ray tracing | `VK_KHR_ray_query` (`rayQuery`), `VK_KHR_ray_tracing_pipeline`, `VK_KHR_acceleration_structure` (rev 13); `minAccelerationStructureScratchOffsetAlignment=256`; `accelerationStructureIndirectBuild=false`, `accelerationStructureHostCommands=false` |
| 8-bit / dot product | `shaderInt8`, `storageBuffer8BitAccess`, `uniformAndStorageBuffer8BitAccess`, `shaderIntegerDotProduct` all true; `shaderFloat16`/`shaderInt16` true; `VK_EXT_shader_image_atomic_int64` present |
| Cooperative matrix | **absent on RADV RDNA2**; present on AMDVLK and llvmpipe here. RDNA3 (14 sets) and RDNA4 (20 sets) measured present |
| Timestamps | `timestampPeriod=10 ns`; `timestampComputeAndGraphics=true`; families 0 and 1 `timestampValidBits=64`; sparse-only family 2 = 0; calibrated-timestamp extensions and host query reset present |
| Queue families | 0: graphics+compute+transfer (1 queue); 1: compute+transfer (4 queues); 2: sparse (1 queue). **No transfer-only family**; dedicated compute family present |
| MSAA | 1/2/4/8 samples for RGBA8/16F/32F, R32_UINT/R32G32_UINT, D32_SFLOAT/D32_SFLOAT_S8_UINT/D16_UNORM; **`D24_UNORM_S8_UINT` unsupported**; `VK_EXT_multisampled_render_to_single_sampled` absent |
| Dynamic/other | `independentBlend`, `logicOp`, `depthBounds`, `alphaToOne`, `sampleRateShading` true; EDS1–3, `vertexInputDynamicState`, `VK_EXT_custom_border_color` true; `VK_KHR_unified_image_layouts` absent; `VK_EXT_ray_tracing_position_fetch` absent |

**Muyo baseline, Debug, validation on, RADV RDNA2, `d636ee7`:** `tests` 95 cases / 1012 assertions all pass
(default and RT); `rg_tests` default 51 cases (49 passed, 2 skipped) / 657 assertions; `rg_tests` RT 51 cases
(50 passed, 1 skipped) / 658 assertions. Skips: AS-direct decision (default only; runs in RT and is correctly
false on AS=16) and the `maxResourceHeapSize` overflow case (RADV max is `UINT64_MAX`). Only the deliberate
`#VUID-vkWaitForFences-pFences-parameter` appears. **There is no on-device BLAS/TLAS trace in Muyo's suite**;
RT coverage in Muyo is builder/barrier level.

**Renderer baseline, Debug, validation on, RADV RDNA2, `7c1be21`:** default configuration 127 cases (126
passed, 1 skipped) / 1855 assertions, exit 0; the only VUIDs are the two deliberate ones from the
DebugCallback fork test. The skip is the RT-only AS case (RT off). RT subset (`"*TLAS*","*ray tracing*"`) 6 cases:
2 passed, 4 skipped / 14 assertions; the four RT heap graph cases skip with *"descriptor heap with an 8-byte AS
descriptor is needed for the RT heap path; this device reports 16 bytes"*, and the B0 probe creates the
null-layout RT pipeline and skips the trace. The full RT build was not run on RDNA2 in the 2026-12-17 pass; the
RDNA3 full RT build (below) later confirmed the five RT skips. **No passing heap-RT hardware row exists on RADV
today.**

### 1.2 RDNA3 host (`qgu-mini-builder`), measured 2026-12-18 — correctness/validation row

| Item | Value |
| --- | --- |
| Host | `qgu-mini-builder` (`192.168.0.226`), Ubuntu 26.04.1, kernel 7.0.0-44, 12 cores / 14 GiB RAM; SSH reachable |
| GPU | **AMD Radeon 740M Graphics (RADV PHOENIX2)**; Phoenix2 `1002:15c8` (iGPU, PCI `0000:09:00.0`, Dell subsystem `1028:0d58`), 5.25 GiB device-local (~4.50 GiB budget), 2.63 GiB host heap |
| Driver / API | RADV, Mesa 26.3.1 - kisak-mesa PPA, Vulkan 1.4.363; driverVersion `0x06803001`; **249 device extensions** |
| Toolchain | SDK 1.4.363.1; loader 1.4.363; validation layer 1.4.363; gcc 15.2.0, CMake 4.2.3 |
| Enumeration | RADV + llvmpipe only; **no AMDVLK ICD/IPC on the host and no AMD implicit layer**; `DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1` exported for parity only |
| Descriptor heap | sampler/image/buffer/AS sizes **16/32/16/16**; alignments 4; `maxPushDataSize=256`; `maxResourceHeapSize=UINT64_MAX`; reserved ranges 0; **AS descriptor = 16** (confirmed by `vkGetPhysicalDeviceDescriptorSizeEXT` and the renderer's skip line) |
| Mesh shaders | `VK_EXT_mesh_shader`; `meshShader=true`, `taskShader=true`; limits identical to RDNA2 (256 output verts/prims, 32 KiB output, preferred mesh invocations 128); `meshShaderQueries=false`. **No mesh draw executed** — capability plus shader compilation only |
| Ray tracing | `VK_KHR_ray_query` + `rayQuery`; `VK_KHR_ray_tracing_pipeline`; `VK_KHR_acceleration_structure` rev 13; `VK_KHR_deferred_host_operations`; `VK_KHR_ray_tracing_maintenance1`; scratch alignment 256; `indirectBuild=false`, `hostCommands=false`; shader group handle 32 / align 16 / base 32 |
| 8-bit / dot / F16 / I16 | `shaderInt8`, storage/uniform 8-bit, `shaderIntegerDotProduct`, `shaderFloat16`, `shaderInt16`, storage-16, image-int64 atomics all true |
| Cooperative matrix | **present on RADV RDNA3**: `VK_KHR_cooperative_matrix` rev 2, 14 property sets at 16×16×16 (int8 and F16), compute stage only, subgroup scope. Property fetch remains caller-triggered (#72) |
| Timestamps | `timestampPeriod=10.019036 ns`; `timestampComputeAndGraphics=true`; families 0–3 `timestampValidBits=64`; sparse-only family 4 = 0; calibrated-timestamp extensions and host query reset present |
| Queue families | 0: graphics+compute+transfer (1 queue); 1: compute+transfer (**4 queues**); 2: video decode; 3: video encode; 4: sparse-only (1 queue, 0 timestamp bits). **No transfer-only family**; family 1 is the non-graphics transfer-capable option |
| MSAA | 1/2/4/8 for RGBA8/16F/32F, R32/R32G32 integer, D32/D32S8/D16; `sampleRateShading=true`; **`D24_UNORM_S8_UINT` unsupported** (same as RDNA2); `VK_EXT_multisampled_render_to_single_sampled` absent |
| Dynamic/other | `independentBlend`, `logicOp`, `depthBounds`, `alphaToOne`, `sampleRateShading` true; EDS1/2/3 + `vertexInputDynamicState`; `VK_EXT_custom_border_color` present; `VK_KHR_unified_image_layouts` present (absent on RDNA2); `VK_EXT_ray_tracing_position_fetch` absent |

**Muyo baseline, Debug, validation on, RADV RDNA3, `d636ee7`:** `tests` 1012 assertions / 95 cases all pass
(default and RT); `rg_tests` default 51 cases (49 passed, 2 skipped) / **656 assertions**; `rg_tests` RT 51
cases (50 passed, 1 skipped) / **657 assertions**. Relative to RDNA2, `rg_tests` has exactly **one fewer
assertion** in each configuration: `DeviceCapabilityTests.cpp:319` has
`if (!bExposesExtension) CHECK(!device.IsCooperativeMatrixSupported());`; RDNA3 exposes the extension, so the
conditional assertion is not taken and the "no cooperative matrix" warning disappears. Skips are the same two
(AS-direct decision in the default build; `maxResourceHeapSize` overflow); only the deliberate
`#VUID-vkWaitForFences-pFences-parameter` appears.

**Renderer baseline, Debug, validation on, RADV RDNA3, `7c1be21`:** full default suite 127 cases (126 passed,
1 skipped) / **1854 assertions** (one fewer than RDNA2 for the same cooperative-matrix conditional check); RT
subset 6 cases (2 passed, 4 skipped) / 14 assertions; **full RT suite 133 cases (128 passed, 5 skipped) / 1866
assertions**. All 5 RT skips are the RT heap cases: the four graph RT heap cases plus
`RenderGraphBuilder: a cached ray-tracing pipeline and its SBT survive a per-frame Build`; all skip with
*"AS descriptor is 16, need 8"*. The null-layout RT pipeline probe passes and warns about the 8-vs-16 mismatch.
Device line: `sizes sampler/image/buffer/AS=16/32/16/16`. **The RT heap path does not run on RDNA3**, exactly as
on RDNA2. The earlier review record's `32/64/16/8` device line was a paste error; the 16-byte AS skip is the
measured fact. One of the two RT-subset passes is the incidental `DebugUIOverlay` "atlas" match (`*TLAS*`
matches "atlas" case-insensitively), not an RT case.

**Role:** correctness/validation row and independent review host for RDNA2/RDNA4 author runs. It is an iGPU and
is not representative of AAA performance.

### 1.3 RDNA4 host (`qgu-big-brain`), measured 2026-12-18 — performance host (GPU0 only)

| Item | Value |
| --- | --- |
| Host | `qgu-big-brain` (`192.168.0.92`), Ubuntu 24.04.5, kernel `6.17.0-35-generic`, 32 cores, 125 GiB RAM |
| GPU | **2× AMD Radeon AI PRO R9700** (RDNA4, `gfx1201`, `1002:7551`, discrete, 32 GiB / 32,624 MiB VRAM each). RADV/Mesa 26.3.2 reports `AMD Radeon AI PRO R9700 (RADV GFX1201)`; identity also from PCI ID `1002:7551`, ASRock subsystem `5413`, 32 GiB and VBIOS. **GPU0** PCI `0000:03:00.0` (`renderD129`/`card2`) used; **GPU1** `0000:83:00.0` busy (~34 GB VRAM in use by another workload, likely an inference job) and untouched; ASPEED display GPU at `05:00.0` |
| Link / clocks | PCIe 5.0 ×16 (32.0 GT/s, current = max); 32 GiB GDDR6; core 0/500/2350 MHz; memory 96/456/772/875/1124/1258 MHz; 27–28 °C idle, 46 W after load |
| Driver / API | System **RADV Mesa 26.3.2 - kisak-mesa PPA**, Vulkan 1.4.363, driverVersion `0x06803002`, 248 device extensions. The earlier 2026-12-18 morning probes used a user-space Mesa 26.3.1 stack; the system Mesa is now 26.3.2 (libdrm 2.4.134, libLLVM21). System loader is 1.3.275; the SDK loader/VVL 1.4.363 is used via `setup-env.sh` |
| Toolchain | Vulkan SDK 1.4.363 + loader 1.4.363 + validation layer 1.4.363 under `~/local/vulkansdk-1.4.363`; X11 dev headers installed and sufficient; GLFW's Wayland backend additionally needs `libxkbcommon-dev` (not installed system-wide; supplied user-space under `~/local/devdeps/root` from Ubuntu 24.04 `libxkbcommon-dev 1.6.0`); CMake 3.28.3, GCC 13.3.0, Catch2/VMA in `~/work/deps` |
| GPU0 selection | **`DRI_PRIME=pci-0000_03_00_0!`** exposes only GPU0. **Do not use `MESA_VK_DEVICE_SELECT=1002:7551!`** — it selects GPU1 (PCI bus `0x83`) because Mesa keeps the last `vid:did` match; retested on Mesa 26.3.2. `pci-...!` is not parsed by `MESA_VK_DEVICE_SELECT`, and `VK_LOADER_DEVICE_SELECT` only reorders. The probes also check PCI BDF and abort if GPU0 is absent |
| Descriptor heap | sampler/image/buffer/AS sizes **16/32/16/16**; **AS descriptor = 16** (heap and descriptor-buffer APIs agree); alignments 4; `maxPushDataSize=256`; `maxResourceHeapSize=UINT64_MAX`; reserved ranges 0 |
| Mesh shaders | `VK_EXT_mesh_shader`; `meshShader=true`, `taskShader=true`; same limits (256 output verts/prims, 32 KiB output, preferred 128); `meshShaderQueries=false`; **no mesh draw executed** |
| Ray tracing | `VK_KHR_ray_query` + `rayQuery`; `VK_KHR_ray_tracing_pipeline`; `VK_KHR_acceleration_structure` rev 13; `VK_KHR_deferred_host_operations`; `VK_KHR_ray_tracing_maintenance1`; scratch alignment 256; `indirectBuild=false`, `hostCommands=false`; `VK_EXT_ray_tracing_position_fetch` absent |
| 8-bit / dot / F16 / I16 | `shaderInt8`, `shaderIntegerDotProduct`, `shaderFloat16`, `shaderInt16`, storage/uniform 8-bit and 16-bit, buffer/shared/image int64 atomics all true |
| Cooperative matrix | **present on RADV RDNA4**: `VK_KHR_cooperative_matrix` rev 2; **20 property sets** at 16×16×16 (FP8, int8, BF16, FP16), compute stage only; property fetch caller-triggered (#72) |
| Timestamps | `timestampPeriod=10.000 ns`; `timestampComputeAndGraphics=true`; families 0–3 `timestampValidBits=64`; sparse-only family 4 = 0; calibrated-timestamp extensions present; `VK_MESA_query_timestamp` absent; a probe timestamp write/read-back worked |
| Queue families | 0: graphics+compute+transfer (1 queue); 1: compute+transfer (**4 queues**); 2: video decode; 3: video encode; 4: sparse-only (0 timestamp bits). **No transfer-only family**; family 1 is the non-graphics transfer-capable option |
| Formats / MSAA | 1/2/4/8 for RGBA8/16F/32F, R32/R32G32, D32/D32S8/D16; **`D24_UNORM_S8_UINT` unsupported** (RADV-wide, same on RDNA2/RDNA3); `VK_EXT_multisampled_render_to_single_sampled` absent; `VK_EXT_custom_border_color` present |
| Memory / limits | 32,624 MiB device-local, 64,337 MiB host-visible; 2 heaps, 7 memory types; `maxPushConstantsSize=256`; `maxStorageBufferRange`/`maxUniformBufferRange=UINT32_MAX`; 8 colour attachments; `maxImageDimension2D=32768`; subgroup size 64 |

**Stack and permanent-install status.** The 2026-12-18 evening pass uses the **system Mesa 26.3.2 RADV**
(`/usr/share/vulkan/icd.d/radeon_icd.json`) with the SDK loader/validation layer 1.4.363 and
`DRI_PRIME=pci-0000_03_00_0!`; the earlier user-space `~/local/radv-26.3.1` stack is no longer needed. A
system-wide install still needs root only for: Vulkan SDK/loader/validation 1.4.363 system-wide (or a wrapper
that sources the SDK), `libxkbcommon-dev` (and optionally the other Wayland/XCB dev packages) for GLFW,
persisted `DRI_PRIME`, and a display session for the GUI app. No kernel/ROCm change is needed (`amdgpu` DKMS
6.19.14 drives `gfx1201`). `AMD_VULKAN_ICD=AMDVLK` is an AMDVLK switching variable and has no effect here:
AMDVLK is not installed on this host (only RADV + llvmpipe enumerate); `AMD_VULKAN_ICD=RADV` is the documented
AMDVLK switch if AMDVLK is ever installed.

**Performance sanity on GPU0.** `perfprobe` (no validation layers, PCI-selected GPU0, 10 ns timestamps):
256 MiB copy → 256 MiB dst, 10 iterations: **610.9 GB/s** effective; dense FMA loop on 256 MiB, 5 iterations:
**≈19.63 TFLOP/s** (deliberately simple shader, not a peak benchmark). With 32 GiB free VRAM, 32 cores, 125 GiB
RAM and PCIe 5.0 ×16, GPU0 is a **viable performance host**. **GPU1 was not disturbed**: its VRAM use stayed
~34.09 GB (a ~0.4 MiB drift across the whole session while the other workload ran); no allocations, queues,
resets or ROCm calls were issued on GPU1.

**Muyo baseline, Debug, validation on, RADV RDNA4 (system Mesa 26.3.2), `d636ee7`:** `tests` 1012 assertions /
95 cases pass; `rg_tests` default 51 cases (49 passed, 2 skipped) / 656 assertions; RT 51 cases (50 passed, 1
skipped) / 657 assertions — identical case/pass/skip counts to RDNA3 and exactly one fewer assertion than RDNA2
for the same cooperative-matrix conditional check. Only the deliberate fence VUID; the custom-border-color
warning (#385) appears. Re-run on the upgraded system stack; counts unchanged.

**Renderer rebuild and verification on RDNA4 (2026-12-18 evening).** The working-tree snapshot (base
`7c1be21` plus the uncommitted WIP; diff sha256 `c83fb36b…`, snapshot 2026-12-18T21:49 -05:00) was synced to
`qgu-big-brain` and rebuilt from source with system RADV 26.3.2 + SDK 1.4.363; GLFW Wayland + X11 both found
(`xkbcommon 1.6.0` via the user-space dev package), and `tests`, `muyo_assetc`, `helloVulkan`, `Shaders` plus
the RT configuration (`FEATURE_RAY_TRACING=ON`) all built. `helloVulkan --help` runs; the GUI was not started
because the SSH session has no X11/Wayland display. On GPU0 with validation on: default suite **141 cases |
140 passed | 1 skipped | 39851 assertions** (exit 0, 29 s; exactly one fewer assertion than the RDNA2 run
because RDNA4 exposes cooperative matrix, so the "absent" conditional check is not taken); RT suite **147 cases
| 142 passed | 5 skipped | 39863 assertions** (exit 0). All 5 RT skips are the AS=16-vs-8 RT heap gate (four
graph RT heap cases plus the cached RT pipeline); only the 2 deliberate fence VUIDs appear. **Release builds
were verified too:** default 141 cases (140 passed, 1 skipped)/39851 assertions and RT 147 cases (142 passed, 5
skipped)/39863 assertions, counts identical to Debug. `muyo_assetc --inspect` validated all four fetched core
packages (sha256 matching the separate asset-pipeline slice's fingerprint record, renderer #33) and the compiler
built `assets/triangle/scene.gltf`. The earlier prebuilt-binary RT subset (6 cases, 2 passed/4 skipped, 14 assertions)
is superseded by this rebuild.

### 1.4 Key probes

- **AS representation via root data (the M5 de-risking).** With SDK Slang 2026.17,
  `RaytracingAccelerationStructure tlas = (RaytracingAccelerationStructure)push.tlasAddress;` lowers to
  `OpConvertUToAccelerationStructureKHR` with no heap AS descriptor. The probes built a 1-triangle BLAS and TLAS,
  pushed the TLAS device address, and traced a ray in a normal pipeline and a descriptor-heap-flagged
  null-layout pipeline (`vkCmdPushDataEXT` + `vkCmdBindResourceHeapEXT`/`vkCmdBindHeapInfoEXT`). On **RDNA2
  (2026-12-17), RDNA3 and RDNA4 (2026-12-18)** both pipelines returned `CommittedStatus=1` (triangle hit),
  `t=2.00`, primitive/instance 0, with **0 validation errors/warnings**. This needs only `shaderInt64` +
  `bufferDeviceAddress`, already in Muyo's floor. **The RT-pipeline (`TraceRay`) variant is not yet tested** on
  any row; Muyo graph integration is not yet tested either. The `VkShaderDescriptorSetAndBindingMappingInfoEXT`
  mapping path remains an untested fallback.
- **Direct heap `.Handle` mismatch on all three rows.** `vkGetPhysicalDeviceDescriptorSizeEXT(ACCELERATION_STRUCTURE_KHR)=16`
  on RDNA2, RDNA3 and RDNA4, while Slang's heap lowering emits a literal `ArrayStride 8` for AS entries. The
  direct per-slot path is therefore mismatched on all three rows; mapping or root-data addressing is required.
- **No passing heap-AS RT row, and RT skip counts.** RDNA2 RT subset: 4 graph cases skip. RDNA3 full RT:
  5 cases skip (the four graph cases + the cached RT pipeline), 1866 assertions, 128 passed. RDNA4 full RT
  (working-tree snapshot, 2026-12-18 evening): 5 cases skip (four graph cases + cached RT pipeline), 39863
  assertions, 142 passed; the earlier RDNA4 RT subset (6 cases, 2 passed/4 skipped, 14 assertions; one pass
  incidental "atlas") is superseded. The null-layout RT pipeline probe passes on all three. Muyo's RT suite is
  builder/barrier/AS-decision level, not an end-to-end trace; a green Muyo RT run is not evidence of heap RT
  tracing.
- **Mesh shader toolchain.** SDK Slang 2026.17 compiles a `[shader("mesh")]` module with
  `-capability spvDescriptorHeapEXT -capability spirv_1_4` to `MeshEXT` + `OpSetMeshOutputsEXT`, and
  `SV_DrawIndex` lowers to `BuiltIn DrawIndex` with `DrawParameters` (already enabled). System `slangc`
  2025.7.1 fails on `spvDescriptorHeapEXT`; the pinned SDK is required. SPIRV-Reflect already reports mesh
  stages (`VK_SHADER_STAGE_MESH_BIT_EXT`); the gap is graph node shape/pipeline creation, indirect-count
  loading, feature verification and cache keys — not shader compilation or reflection. **No mesh draw has been
  executed on any of the three rows**; M1 evidence is capability plus shader compilation/reflection.
- **Renderer tree.** A tested GPU frustum-culling compute path exists (`prepareDrawCmdBuffer.comp.heap.slang`,
  culling tests, async-compute indirect-count test) but is not wired into the app; "no culling" in the plan's
  table was stale about the tree. Base Sponza exists only in `~/Downloads` (3.75 M tris, 2.05 M verts, 405
  primitives, 155 nodes, 72 4K images, 27 OPAQUE + 1 BLEND, no MASK); add-ons/Candles/Knight/Jungle/material
  lab are absent. The importer is ASCII-glTF only, rejects `MASK`, ignores strides/TANGENT/COLOR_0/doubleSided,
  and eagerly loads textures as RGBA8 single-mip (~4.5 GiB for base Sponza against a 4.86 GiB RDNA2 budget and a
  4.50 GiB RDNA3 budget). At `7c1be21`, meshoptimizer is built but unused by renderer code and there is no
  meshlet compiler or package format yet. **Alpha-mask and KTX2 are now first-delivery scope**, so these are
  scheduled work, not deferrable notes (renderer #2/#29/#30/#31/#33).
  (At `7c1be21` there is no meshlet compiler/package or asset fetch. The working-tree work — renderer
  #29/#30/#31/#33 — is not committed or landed, but its 2026-12-18 snapshot was built and tested on RDNA4;
  see §1.3 and `/tmp/feasibility/hw/rdna4/verify/summary.md`.)
- **Tooling and profilers.** No RGP, Nsight Graphics or heap-capturing RenderDoc is available on the RADV
  hosts; RenderDoc's heap-path limitation is Muyo #303; the renderer has no CI (renderer #4). Performance
  claims on RDNA4 need the named host and the `[test device]` line.
- **Windows / NVIDIA / AMDVLK / RDNA3.5.** Windows RDNA2 is untested pending AMD Windows driver capability (heap
  availability on RX 6000 is the open question; not permanently unsupported). NVIDIA is relaxed, outside current
  acceptance; #233/#262/#223/#238 and renderer #18 stay open. AMDVLK lacks the heap and untyped pointers (local
  `rg_tests` 27 passed / 24 skipped) and is excluded. RDNA3.5 has no hardware or evidence. llvmpipe is
  correctness/validation only and never hardware evidence.

## 2. What the 2026-12-18 scope changes

| Area | Change |
| --- | --- |
| Acceptance rows | **RADV RDNA2** (`qgu-z13`, measured 2026-12-17, Mesa 26.3.1), **RADV RDNA3** (`qgu-mini-builder`, measured 2026-12-18, Mesa 26.3.1) and **RADV RDNA4** (`qgu-big-brain` GPU0, measured 2026-12-18, system Mesa 26.3.2; full renderer rebuild/test verified 2026-12-18 evening). RDNA4 is the performance host; RDNA2/RDNA3 are correctness/validation rows. Windows is untested pending AMD Windows driver capability; NVIDIA is relaxed/outside acceptance; AMDVLK is excluded; RDNA3.5 has no hardware. Always record device/Mesa/loader/VVL and the `[test device]` line; on RDNA4 `source ~/work/renderer-wip/env-verify.sh` (SDK loader/VVL + candidate RADV ICD + `DRI_PRIME=pci-0000_03_00_0!`) or the equivalent; never use `MESA_VK_DEVICE_SELECT=1002:7551!`. |
| M1, M2, M4, M6, M7, M8, M10, M12, M13 | Unchanged in substance. All three RADV rows expose the required features (measured; D24S8 unsupported; cooperative matrix absent on RDNA2, present on RDNA3/RDNA4; descriptor sizes 16/64/16 vs 16/32/16; AS=16 on all three; mesh limits identical). RDNA3/RDNA4 rows are now measured, not pending. |
| M3 | Not feasible as written without NVIDIA. Reduced to a byte-exact heap structured-buffer probe on RADV RDNA2/RDNA3/RDNA4 + documented NVIDIA divergence and workaround; 2–4 days. **#407** created; #233/#262 stay open. |
| M5 | NVIDIA RTX 30 acceptance removed; #223/#238/renderer #18 become open, outside-acceptance rows. Root-data BDA compute ray query is proven at driver level on **all three** RADV rows; RT-pipeline `TraceRay` variant and graph integration remain; no passing heap-AS RT row yet; keep #287. Effort 6–10 days (+4–8 mapping fallback). **#399** created. |
| M9 | Closes as a written matrix/design decision, not a second binding tier. RADV RDNA2/RDNA3/RDNA4 have the heap; Windows RDNA2 untested pending AMD Windows driver capability (not permanently unsupported); AMDVLK excluded; NVIDIA relaxed; RDNA3.5 no hardware. Revisit only if a supported consumer device lacks the heap. **#401** created. |
| M11 | "Dedicated transfer family" acceptance is not achievable on **any** of the three RADV rows (no transfer-only family; family 1 compute+transfer is the non-graphics option). Reword to transfer-capable selection + same-family dependency + cross-execution ownership. **#403** created. |
| M12 | Evidence corrected again: barriers hard-code mip 0/layer 0; multi-layer views violate VUID 04973; multi-mip attachments violate VUID 12486. Split M12a (fix, 3–5 days; **P1**) and M12b (ranges/views/tracking, 8–14 days); M12a is pulled earlier and is a KTX2/mip first-delivery dependency. **#404** created. |
| Review/process | RDNA2/RDNA3/RDNA4 rows satisfy the two-machine rule for hardware rows; RDNA3/RDNA4 are remote hosts. RDNA4 GPU1 is busy and must not be used. The RTX 3090 host is no longer required for acceptance; it may still review device-independent changes. |
| Performance | RDNA4 GPU0 (Radeon AI PRO R9700) is the preferred performance host: 32 GiB VRAM, 32-core host, 125 GiB RAM, PCIe 5.0 ×16, ~611 GB/s copy, ~19.6 TFLOP/s simple FMA sanity. RDNA2/RDNA3 are iGPUs; their rows are correctness/validation and relative A/B only. Performance claims name the host and carry `[test device]`. |
| First-delivery scope | **Alpha-mask and KTX2/BCn/mips are first-delivery scope.** Importer (#29), KTX2/mips/VRAM (#2/#30), scene fetch (#33) and M12a (#404) move earlier; clay is a bring-up milestone, not the final gate. Phase 0 renderer effort rises to ≈18–28 days and phase 1 to ≈50–70 days. |
| Tracking | Issues created: Muyo #397–#408; renderer #29–#34. Existing #197/#144/#80 extended; #144/#287 raised to P1 Graph parity; #197/#144 gained `api-change`; renderer #2 critical path `Yes`; M3-reduced #407 and hardware #408 created. Issue map in §9. |

## 3. Requirement-by-requirement assessment

Effort is implementation engineering-days, excluding review latency and CI/doc overhead (which are material
in this repository: both configs, Debug+Release, sanitizers where relevant, docs regeneration, changelog,
two-machine review). Ranges are low/high, not commitments.

| ID | Verdict under the 2026-12-18 matrix | Effort (d) | Main risk / required change | Issue |
| --- | --- | --- | --- | --- |
| M1 | **Feasible**; no NVIDIA dependency | 9–15 (first slice 4–6) | Heap+mesh pipeline runtime on RADV not yet demonstrated; stage-aware node/PSODesc/cache design; no mesh draw executed yet | [#397](https://github.com/v3c70r/Muyo/issues/397) |
| M2 | **Feasible**, larger than documented | 10–18 (first slice 5–8) | Async trace delivery API; clock-domain/calibration policy; missing per-node/queue trace fields; timestamps measured on all three rows | [#197](https://github.com/v3c70r/Muyo/issues/197) |
| G1 | **Feasible; P0** | 1–2 | Depth clear hard-coded `1.0f`; per-attachment depth/stencil clear declaration and test | [#406](https://github.com/v3c70r/Muyo/issues/406) |
| M3 | **Not feasible as written**; reduced form feasible | 2–4 (reduced) | NVIDIA root cause blocked; #233 mechanism unconfirmed; RADV byte-exact probe missing; RDNA2/RDNA3/RDNA4 rows read existing probes correctly | [#407](https://github.com/v3c70r/Muyo/issues/407) (+#233/#262) |
| M4 | **Feasible** | 6–10 | Feature ownership/verification; AS-read stage is RT-hard-coded (shared M5); #287; cooperative matrix optional (RDNA2 absent, RDNA3/RDNA4 present) | [#398](https://github.com/v3c70r/Muyo/issues/398) (+#287) |
| M5 | **Feasible with spike**; driver path proven on all three RADV rows | 6–10 (+4–8 mapping fallback) | Graph integration + RT-pipeline root-data variant; no passing RADV RT row yet; RT heap cases skip on all three | [#399](https://github.com/v3c70r/Muyo/issues/399) |
| M6 | **Feasible**; minimal contract first | 2–4 minimal; 10–18 full | Build sizing/scratch/lifetime; persistent-vs-per-slot; in-flight > 1 (G2) | [#400](https://github.com/v3c70r/Muyo/issues/400) |
| M7 | **Feasible** | 7–12 | Resolve-pairing API; depth roles/modes; D24S8 unsupported on all three; pipeline matching | [#144](https://github.com/v3c70r/Muyo/issues/144) |
| M8 | **Feasible**; small after M4 | 3–5 with M4 (5–8 standalone) | Device-owned 12/13 feature structs; unsupported-tier testing; cooperative matrix separate (RDNA3/RDNA4 present, RDNA2 absent) | [#80](https://github.com/v3c70r/Muyo/issues/80) |
| M9 | **Close by decision + matrix** | 3–6 | Windows RDNA2 untested pending AMD driver capability (not permanently unsupported); RDNA3.5 no hardware; external AMD/DXVK claims need citations | [#401](https://github.com/v3c70r/Muyo/issues/401) (+#408) |
| M10 | **Feasible; split or defer** | 2–4 contract; 8–14 caches; +15–25 parallel; full 23–40 | Single-threaded caches/pools; TSan is device-free only; no CI TSan | [#402](https://github.com/v3c70r/Muyo/issues/402) |
| M11 | **Partially feasible; wording wrong** | 10–18 Muyo + 3–5 renderer | No transfer-only family on any of the three RADV rows; family 1 compute+transfer; same-family wait edge; cross-execution ownership | [#403](https://github.com/v3c70r/Muyo/issues/403) |
| M12 | **Feasible; latent barrier bug; M12a P1** | 11–19 (3–5 M12a fix + 8–14 M12b ranges) | Every image barrier is mip0/layer0 today; multi-layer views and multi-mip attachments fail; M12a before KTX2/mip first delivery | [#404](https://github.com/v3c70r/Muyo/issues/404) |
| M13 | **Feasible; scope overlaps M7** | 11–19 (10–17 with M7) | Dynamic-state ownership; pipeline-key completeness; feature enable/verify; generic vertex input; M13a earlier for compositing | [#405](https://github.com/v3c70r/Muyo/issues/405) |

### M1 — Mesh-shader graphics pipelines through the graph (P0)

**Verified:** graphics nodes are hard-coded to two modules (`ValidateNodeShape`,
`RenderGraphBuilder.cpp:2253`; `PipelineStateBuilder::setShaderModules` takes exactly two and assigns
VERTEX/FRAGMENT); `CreatePipelineFromPSODesc` always builds vertex input and calls it; only
`vkCmdDrawMeshTasksEXT` is loaded; no runtime mesh capability query/verification; `vkr` app requests no mesh
extension. **Corrections to the evidence:** pipeline creation is at `RenderGraphBuilder.cpp:1808` (not ~1830); a
mesh+fragment pair today would be assigned vertex/fragment stage bits and **fail at
`vkCreateGraphicsPipelines`**, not silently build; three modules are rejected at `AddNode`. **Already present:**
`DRAW_COMMAND_BUFFER`/`INDIRECT_BUFFER` roles and policies (compute write → `DRAW_INDIRECT` read), mesh/task
stage bits in `SAMPLED` barriers and trace names, `RecordEnabledStages` reacting to a caller mesh feature chain,
and `shaderDrawParameters`/`drawIndirectCount`. **Work:** query/verify mesh (+optional task) capability and
properties; load `vkCmdDrawMeshTasksIndirectEXT` and `...IndirectCountEXT`; stage-aware `PSODesc`/pipeline
creation with no vertex input/assembly; derive and validate stage sets from shader reflection; stage layout in
`MakePipelineKey`; renderer mesh+fragment heap shaders + indirect-count path. **Traps:** task+mesh
ordering/VUIDs; task off by default; mesh-invalid dynamic states; enabling mesh changes `EnabledPipelineStages()`
and sampled-barrier masks; role choice for count buffers (`INDIRECT_BUFFER` vs heap-bindable
`DRAW_COMMAND_BUFFER`); Mesa 26.2 known RADV heap non-uniform buffer-pointer limitation (avoid depending on it
for culling data); first runtime evidence should be a trivial mesh+fragment heap draw before culling
integration. **Hardware:** all three RADV rows expose mesh shader/task shader with identical limits (256 output
vertices/primitives, 32 KiB output, preferred mesh invocations 128); the 64v/126t and 128v/256t profiles fit.
**No mesh draw has been executed on any row** — acceptance still requires one. Rows become RADV RDNA2 + RDNA3 +
RDNA4; no RTX gate.

### M2 — GPU timestamp queries and real per-node timing (P0)

**Verified:** trace `gpu`/timestamp fields are reserved and `capabilities.timings=false`; there is no query
pool API or `vkCmdWriteTimestamp2`; `timestampValidBits`/`timestampPeriod` are discarded. **Additional gaps
beyond the doc:** `TraceNode` has no GPU interval and there is no whole-queue interval field, so per-node and
per-queue timing needs public schema/serialization work, not only values; `SetTraceSink` fires at submission,
so async readback needs a separate timing result/sink and must not change the synchronous structural trace.
**Work:** device query-pool API (create/reset/write/read/availability, `VK_QUERY_RESULT_64_BIT |
VK_QUERY_RESULT_WITH_AVAILABILITY_BIT`, no `WAIT_BIT` steady state); per-slot query state and resets outside
render passes; timestamps around node/segment boundaries; per-node and queue intervals in the trace; opt-in
timing; explicit clock-domain/calibration policy (`timestampComputeAndGraphics` and calibrated timestamps are
not themselves a cross-queue comparability proof; do not sum overlapping intervals into a frame time);
`valid=false` on zero-valid-bit queues. **Hardware:** all three rows have timestamps on graphics and compute
families — RDNA2 `timestampPeriod=10 ns`, families 0/1 = 64 bits, sparse 0; RDNA3 `10.019036 ns`, families 0–3
= 64 bits, sparse family 4 = 0; RDNA4 `10 ns`, families 0–3 = 64 bits, sparse family 4 = 0 — plus calibrated
timestamps and host query reset. Dedicated compute is present on all three; test both dedicated-compute and
single-family llvmpipe. Pipeline-statistics queries are optional; note `meshShaderQueries=false` on all three.

### G1 — Per-attachment depth clear values (P0; #406)

**Verified:** `BeginRendering` clears depth attachments with `{1.0f, 0}` (`RenderGraphBuilder.cpp:3100–3102`);
colour clears come from `attachmentClearValues`, depth is not declarable; `CompareOp::GREATER` exists, so the
clear value is the missing piece for 32-bit reversed-Z depth and two-phase Hi-Z. **Work:** add per-attachment
depth/stencil clear values to the node declaration, use them in `BeginRendering`, validate, keep `1.0f` default.
**Effort 1–2 days; tracked as P0 (#406)**; do before phase-1 Hi-Z. G2 and G3 are in §4.

### M3 — Heap structured-data reads on NVIDIA (P1 conditional, reduced; #407)

**Verified:** #262 documents array-typed struct members returning garbage on RTX 3090 driver 595.99.02 while
SPIR-V is well-formed and RADV reads correctly; the GBUFFER path was flattened; the culling shader still reads
`PerObjData::vAABBMin/Max` with a `TODO(#262)`. #233's offset-drop mechanism is explicitly
*suspected/unconfirmed* (NVIDIA value-dependent divergence; RADV monotonic). No RADV offset/array failure was
observed on any of the three RADV rows, but the existing probes are indirect (no byte-exact heap readback
probe). **Under the 2026-12-18 matrix:** M3 cannot be completed as written; the root cause is on NVIDIA and
blocked without that hardware. Reduce to: add byte-exact heap `StructuredBuffer` probes (nested array member and
non-zero offset, offsets 16/24/64/320) on RADV RDNA2/RDNA3/RDNA4, keep the flattening workaround and a removal
issue, record a driver-version-gated NVIDIA limitation, remove RTX 30 from Done-when. Effort 2–4 days. Reopen
only if NVIDIA rows return; #233/#262 stay open.

### M4 — Runtime ray query and feature tiers (P1; #398)

**Verified:** `IsRayTracingSupported()` is compile-time `FEATURE_RAY_TRACING`; no ray-query policy/tests; caller
passes RT extension feature structs; the device owns the promoted 1.1/1.2/1.3 structs (so consumers cannot set
`shaderInt8`/8-bit/dot-product fields), while extension feature structs can be appended. **Traps:** the
`ACCEL_STRUCTURE` READ barrier stage is hard-coded to `RAY_TRACING_SHADER_BIT_KHR` (`ResourceUseResolver.h:172`);
with ray query but no RT pipeline the stage is filtered out and barrier derivation throws, and with RT pipeline
on a compute ray-query node gets the wrong stage (VUIDs 03927/06256); caller feature chains are not verified
against the physical device; duplicate feature structs are not generally detected; `RecordEnabledStages`
rewrites `vpFeatures` `pNext` in place; cooperative-matrix property enumeration must stay lazy (#72); 16-bit
storage/F16 arithmetic are already required while `shaderInt16` is not. **Work:** capability tier/request/report
(mesh, ray query, RT pipeline, 16-bit storage/F16, 8-bit, dot product, cooperative matrix; later compute
derivatives/64-bit atomics), verify caller extension features, make the AS-read stage queue/tier-aware, runtime
ray query separate from RT pipeline and `FEATURE_RAY_TRACING`, retire compile-time gating, fix #287, add compute
ray-query tests. **Hardware (all three rows):** ray query, RT pipeline, AS, 8-bit/dot-product, F16/I16 and
image-int64 atomics supported; cooperative matrix absent on RDNA2, present on RDNA3 (14 sets) and RDNA4 (20
sets), compute-only, optional. #287 (not NVIDIA-specific) must be fixed.

### M5 — Acceleration-structure representation and RT correctness (P1; #399)

**Verified:** direct heap AS path is rejected on RADV because Slang emits an 8-byte AS stride while RADV's AS
descriptor is 16 bytes on RDNA2, RDNA3 and RDNA4; only `QueueType::RAY_TRACING` nodes are guarded (a compute
AS-use node would be silently mismatched); the null-layout RT pipeline itself creates on all three. **New
evidence:** root-data TLAS address + `OpConvertUToAccelerationStructureKHR` works on **all three rows** in both
normal and heap-flagged null-layout compute pipelines with a correct hit and clean validation (see §1.4). **No
passing heap-AS RT row exists**: renderer RT heap cases skip on all three (RDNA2 subset 4; RDNA3 full RT 5
skips/1866; RDNA4 subset 4); the RT-pipeline `TraceRay` variant is untested. **Work:** make the AS representation
a capability decision for both ray query and RT pipeline (leading candidate: root-data device address +
`OpConvertUToAccelerationStructureKHR`; mapping path as fallback); pass TLAS address via
`PushData`/`AllocateRoot`; keep the graph's AS use for build→read barriers and lifetime; fix the AS-read stage
and ensure build stage is enabled; migrate renderer RT shaders (`.Handle` → address constructor); make B0 trace
on 16-byte implementations; unskip/rewrite the renderer RT heap cases; run on RDNA2/RDNA3/RDNA4. **Traps:**
`maxPushDataSize=256` (current RayPush is 144 B; multiple TLAS/per-draw data needs root memory); 256-byte AS
address alignment; refit keeps the address, recreation changes it; build→read ordering is host/use-declared; a
heap-free module in a heap-flagged pipeline needs validation evidence. **NVIDIA:** #223/#238/#18 recorded as
open, outside-acceptance rows; #287 fixed; #19 related (old A7 checklist, not the M4/M5 tracker). **Still to
prove:** RT-pipeline `TraceRay` root-data variant, in-flight > 1, async compute handover, and RADV validation
layer behaviour inside Muyo's graph.

### M6 — AS ownership and build integration (P1 minimal / P2 full; #400)

**Verified:** AS resources can be imported, bound and barriered; `ResourceDesc` is buffer/image only; the
allocator has no AS creation; the BVH pool is unreachable from the graph; builds/scratch/refit/double buffering
are renderer-managed today. **Recommendation:** phase-3 minimum is a documented and tested **host-owned AS
contract** (2–4 days): import, stable address, build/refit in-node write barrier, ray-query read barrier with
M4/M5's stage fix, backing-buffer bits and 256-byte creation offset, scratch ownership, queue handover, in-flight
rules, no graph-managed compaction/refit. **Full graph-owned AS** is 10–18 days and a P2 follow-up: build-size
declaration cannot be derived from a desc alone, transient AS needs per-slot copies, persistent graph-owned
resources are rejected at `inFlightCount > 1` (G2), and scratch/refit lifetimes need design. The renderer already
owns an `AccelerationStructure`/`RayTracingSceneManager`, so the minimal contract fits the near-term RT plan;
all three RADV rows support device-side build/refit/copy with scratch alignment 256.

### M7 — MSAA images and resolves (P1; #144)

**Verified:** `ImageResourceDesc` has no sample count and `MakeImageCreateInfo` hard-codes 1; `RESOLVE_ATTACHMENT`
is a stub skipped by `BeginRendering`; no resolve pairing; PSODesc carries sample count/shading but has no
alpha-to-coverage/sample mask/locations; no pipeline matching. **Work:** sample count plumbing through
desc/create-info/cache key/transient class; format/sample query at Build; resolve pairing API (which target
resolves from which source, mode, color vs depth); depth-resolve role and queried modes; dynamic-rendering
resolve attachments; pipeline matching validation (named Build error); alpha-to-coverage (move sample
mask/locations to M13); 2x/4x color/depth resolve tests. **Traps:** **`D24_UNORM_S8_UINT` is unsupported on all
three RADV rows** (RADV-wide; use D32/D32S8 or a queried fallback); layered views and multi-mip attachments are
broken today (M12a); clear-value indexing must exclude resolve targets; pipeline/attachment sample mismatch
otherwise surfaces at draw (VUIDs 07285/07286). **Hardware:** all three rows support 1/2/4/8 samples for the
needed formats; `VK_EXT_multisampled_render_to_single_sampled` absent. `VK_KHR_unified_image_layouts` present
only on RDNA3/RDNA4 and must not be required.

### M8 — 8-bit and integer-dot-product tiers (P1; #80)

**Verified:** the four features are fields of device-owned Vulkan 1.2/1.3 structs, none set/queried; consumers
cannot supply the standalone 8-bit/dot-product structs alongside them (VUIDs 02830/06532); **all four are true
on RDNA2, RDNA3 and RDNA4**. **Work:** query, enable-where-supported, expose independently in M4's tier report
and device line; embedded kernels for int8 arithmetic, storage 8-bit, uniform+storage 8-bit and DP4a, with a
dispatch/result check; unsupported-tier policy test via profiles/policy. **Wording:** FSR/XeSS are motivation
and candidates, not repo-verified requirements; keep cooperative matrix separate and optional (RDNA3/RDNA4
present, RDNA2 absent; lazy #72). 3–5 days once M4 tiers exist.

### M9 — Binding matrix and heap-floor decision (P2 decision; #401)

**Verified:** D1 keeps the heap floor and no fallback; the renderer requests both heap extensions unconditionally
and fails without them; AMDVLK lacks both; RADV RDNA2, RDNA3 and RDNA4 all have both (measured). **Under the
2026-12-18 matrix:** D1's reopened-by condition ("a supported consumer device without the extension") is not
met while Windows RDNA2 is untested. Close M9 as a written **supported-device matrix + decision**: Linux/RADV
with Mesa 26.1+ (RADV descriptor heap merged in 26.1, enabled by default from 26.2; verified on 26.3.1) on
RDNA2, RDNA3 and RDNA4; Windows RDNA2 untested pending AMD Windows driver capability (not permanently
unsupported); AMDVLK excluded; NVIDIA relaxed; RDNA3.5 no hardware; non-heap devices named excluded. Add a
heap-less `Build()` rejection test; record RDNA2/RDNA3/RDNA4 runs. Effort 3–6 days. No second tier now; a second
tier would be 60–120+ days and is not recommended. Revisit only if a supported consumer device lacks the heap.
Note linux lavapipe CI skips heap cases; a green lavapipe run is not heap evidence. Hardware rows/setup:
[#408](https://github.com/v3c70r/Muyo/issues/408).

### M10 — Parallel recording and thread-safe graph state (P2; #402)

**Verified:** builder/caches/pools are single-thread; `DescriptorHeapService` is implicitly single-threaded
(global execution index/ring cursor); command pools are per device; execution is serial; the renderer does run
`Build()` on a worker after `Execute()` returns while GPU work is pending (allowed; must stay safe, not
concurrent recording). **Split:** M10a — document the threading contract, make shared caches thread-safe
(pipeline cache concurrency needs care), per-thread/guarded command pools, multiple-builder rules (2–4 days
contract; 8–14 with caches/pools); M10b — opt-in parallel node recording with precomputed per-node barrier
batches and deterministic plan/descriptors/roots/trace (15–25 days). Concurrent `Build()` + `Execute()` is a
third, larger item and is not required by Done-when. The Done-when already permits stating a permanent
single-thread boundary; that is a legitimate near-term answer. TSan is device-free/report-only (#183); CI has
no TSan job. Not needed for the first renderer delivery.

### M11 — Transfer-capable upload/readback queue and topology (P2; #403)

**Verified:** `COPY` nodes record on graphics today; `CreateDevice` selects only graphics/present/compute; no
transfer pool; `SetData` is synchronous on graphics. **Hardware reality (all three RADV rows):** no
transfer-only family. RDNA2: family 0 graphics+compute+transfer (1 queue), family 1 compute+transfer (4
queues), family 2 sparse. RDNA3/RDNA4: family 0 graphics+compute+transfer (1 queue), family 1 compute+transfer
(4 queues), families 2/3 video decode/encode, family 4 sparse (0 timestamp bits). Family 1 is the only
non-graphics transfer-capable option; AMDVLK's transfer-only family is excluded by the heap floor. **Work:**
select transfer-only → second queue on a transfer-capable non-graphics family (RADV family 1) → graphics
fallback, by flags rather than hard-coded family indices, and report the mode in the topology line; transfer
pool; execution plan mapping; **same-family queue dependency wait** (the current plan emits transfers only across
differing families, so two queues in family 1 would have no wait edge); **cross-execution ownership** (access
state resets each execution; transferring every frame needs last-owner tracking); async upload API; tests.
Effort 10–18 Muyo + 3–5 renderer. Rewrite Done-when to name the topology actually available; keep the
dedicated-transfer-only row as a loudly skipped case unless a host provides it. Not needed for phase 1;
prerequisite for large-scene streaming.

### M12 — Image subresource ranges, per-use views and barrier correctness (M12a P1, M12b P2; #404)

**Evidence correction (important):** the document said "barriers cover the whole image"; in code **every
image barrier is hard-coded to mip 0/layer 0** (`RenderGraphBarrier.h` release/acquire/derive at 321/386/469 and
`RenderGraphBuilder.cpp:3181` present transition). `ImageResourceDesc` supports arbitrary `mips`/`layers` and
views span all levels, so multi-mip sampled/storage images are already barrier-incorrect beyond mip 0; a
multi-mip attachment is not rejected but fails dynamic-rendering validation (attachment view must be single-mip,
VUID 12486); multi-layer views are created as `2D` with `layerCount > 1`, violating
`VUID-VkImageViewCreateInfo-imageViewType-04973`. There is also no per-subresource view: heap image descriptors
use the full-range view. **Split:** M12a (3–5 days, **P1**) fix whole-image ranges, view types, and reject or
map multi-mip attachments; add regression tests. M12b (8–14 days, P2) add optional per-use ranges and per-use
views, per-subresource state/hazard tracking (conservative whole-image fallback allowed), interactions with
imported layout state, host writes, alias handovers and queue transfers. No hardware blocker; **needed before
mipmapped/KTX2 textures are sampled or streamed**, which is first-delivery scope now, so M12a precedes the
KTX2/mip work. RDNA2/RDNA3/RDNA4 validation runs required.

### M13 — Complete dynamic pipeline state and generic vertex input (P2; #405)

**Verified:** four blend factors, two ops; per-attachment blend exists; no independentBlend, blend constants,
logic op, depth bounds, sample mask/locations, alpha-to-coverage, dynamic-state list, or generic vertex input;
only GENERIC/UI layouts; feature support covers only depthClamp/fillModeNonSolid/sampleRateShading;
`depthBiasClamp` is absent from `PSODesc` despite builder support, and `depthBiasConstant` is an integer cast to
float. #371 already applies existing keyed fields (multisample, depth bias/clamp, stencil). **Work:** complete
blend factors/ops, independentBlend, blend constants, logic op, depth bounds, sample mask, sample locations,
configurable dynamic-state list, generic vertex input, depth-bias clamp/float, feature enable/verify and
`PSODescFeatureSupport`, `PSODescVulkanState` storage and `MakePipelineKey` coverage, dynamic-state
ownership/set calls, tests. Keep alpha-to-coverage with M7 (hair needs it); M13 owns sample mask and sample
locations. Design generic vertex input together with M1's no-vertex-input mesh path. 11–19 days (10–17 with M7
overlap). Phase 5 material/transparency work; **M13a (blend/dynamic bias) can land earlier for compositing** and
is pulled earlier. Hardware: all three RADV rows support `independentBlend`, `logicOp`, `depthBounds`,
`alphaToOne`, `sampleRateShading`, EDS1/2/3, `vertexInputDynamicState`; `VK_EXT_sample_locations` support on
RDNA2/RDNA3/RDNA4 as queried; `VK_EXT_multisampled_render_to_single_sampled` absent.

## 4. Missing requirements and evidence corrections

1. **G1 — depth clear values (P0; #406).** `BeginRendering` clears depth attachments with `{1.0f, 0}`
   (`RenderGraphBuilder.cpp:3100–3102`); the plan requires 32-bit reversed-Z depth (clear `0.0`).
   `CompareOp::GREATER` exists, so this is the missing piece. Add per-attachment depth/stencil clear values to
   the node declaration/PSO path and a test. 1–2 days; do before Hi-Z (phase 1). Tracked as P0 in
   [Muyo-Requirements.md](Muyo-Requirements.md).
2. **G2 — persistent graph-owned resources at `inFlightCount > 1`.** Rejected by name
   (`RenderGraphBuilder.cpp:2942–2959`). This is a documented contract, not necessarily a bug: use imported
   per-execution resources re-pointed per slot (#83), or run in-flight = 1. The plan and benchmark must state
   which Hi-Z history/persistent-visibility pattern the renderer uses; graph-owned persistent resources are not
   available for it at >1 in-flight. This also constrains full graph-owned persistent AS (M6).
3. **G3 — D32 sampling coverage.** Depth sampling is declared by the existing renderer path but not exercised
   by a test; add once the first depth-consuming pass exists (phase 1).
4. **AS read stage (M4/M5).** `ACCEL_STRUCTURE READ` is RT-hard-coded; compute ray query needs compute stage
   (or tier-dependent), otherwise the ray-query acceptance cannot pass even with the BDA fix. Fold into M4/M5
   and test both rayQuery-only and RT-pipeline configurations.
5. **M2 schema/sink.** Per-node/queue timing fields do not exist and the trace sink is synchronous; M2's
   scope includes API/schema work or a separate asynchronous timing result.
6. **M12 baseline bug** (above) and **M7 resolve pairing** are unstated design items that change effort. M12a
   is P1 now because KTX2/mips are first-delivery scope.
7. **Renderer/plan corrections:** GPU culling test path exists (not wired); mesh compilation/reflection
   already work; base Sponza only and RGBA8 memory exceeds the RDNA2/RDNA3 iGPU budgets; add-ons, Candles,
   KTX2 tools, RGP/Nsight and converters absent; RenderDoc cannot capture the heap path (#303); renderer has no
   CI (#4); RDNA4 system Mesa 26.3.2 works and a full working-tree rebuild/test pass was verified on 2026-12-18
   evening (system-wide SDK/VVL and `libxkbcommon-dev` still need root; `AMD_VULKAN_ICD=AMDVLK` is a no-op
   because AMDVLK is not installed).
8. **Evidence wording:** M3's #233 mechanism is unconfirmed; M13's "complete" needs the explicit list; M11's
   "dedicated transfer family" does not match **any** of the three RADV rows; M9's Windows RDNA2 premise is
   untested pending AMD Windows driver capability (not permanently excluded); M5 now has a proven compute
   ray-query BDA path on all three rows, but the RT-pipeline variant and a passing heap-AS RT row are still
   unproven; M2's timestamps are measured on all three rows.

## 5. Renderer dependency map and delivery envelope

| Renderer phase / feature | Muyo needs | Renderer work / external blockers | Gate under the 2026-12-18 matrix |
| --- | --- | --- | --- |
| **0. Enablement** | M1 (#397), M2 (#197), G1 (#406); M9 decision (#401); M12a (#404) | mesh+fragment shaders, indirect-count path, benchmark harness (#32), fetch manifest (#33), importer alpha-mask/GLB/doubleSide/tangent (#29), KTX2/BCn/mips/VRAM (#2/#30), baseline | Trivial mesh+fragment heap pipeline + GPU-written indirect count, validation clean, on RADV RDNA2/RDNA3/RDNA4; core scene fetched/imported with alpha-mask and KTX2/mips; baseline run on RDNA4 GPU0 (performance) and correctness rows |
| **1. GPU-driven geometry** | M1, M2; G1; M12a; M3 probe off-path (#407) | meshlet compiler/package (#31), instance/meshlet culling, two-phase Hi-Z, mesh visibility pass, debug resolve, IA reference, tests, benchmark matrix, alpha-mask foliage bucket, textured core scene | Correctness vs CPU reference and IA parity on RADV RDNA2/RDNA3/RDNA4; the textured core scene including alpha-masked Trees/Ivy renders; performance on RDNA4 GPU0; no RTX gate |
| **2. Visibility-buffer shading** | M12a (scheduled in phase 0/1) + M12b for streaming; M11 later (#403); M13a (#405) for transparency; M7 (#144)/M8 (#80) for AA/upscaling | material resolve/PBR, material lab, memory budget; KTX2/mips already in place | Core Sponza textured path; 4.5 GiB RGBA8 textures do not fit the iGPUs — KTX2/mips are required before this phase; material-lab baseline; RDNA rows |
| **3. RT shadows/GI** | M4 (#398), M5 (#399), M6-minimal (#400); M2 for budgets | host-owned BLAS/TLAS, ray-query compute passes, alpha-aware queries, denoiser; RT-pipeline `TraceRay` variant; renderer RT heap unskip | Ray query matches CPU reference on RADV RDNA2/RDNA3/RDNA4; RT-pipeline variant proven or recorded; BDA TLAS; no NVIDIA gate |
| **4. Virtual geometry / animation** | M10 (#402), M11 (#403), M12b (#404), M5/M6 for dynamic BLAS | CLOD, software raster, streaming, GPU skinning, BLIT/converters, Knight/Jungle | Not reachable near-term; M11's dedicated-transfer-only row needs hardware outside RADV; RDNA4 performance; assets/tools absent |
| **5. Advanced materials** | M7, M8, M13, M4 tiers (#398/#144/#80/#405) | skin/hair/cloth BRDFs, material lab, denoiser/upscaler | Out of near-term scope; measured on every RADV row |

**Phase 0 envelope:** ≈**8–12 Muyo days** (M1 4–6, M2 4–6) + G1 (1–2 days) + ≈**18–28 renderer days** (previous
10–15 + importer 3–5 + KTX2/mips/VRAM 5–8 + assets 2–4), i.e. roughly **5–8 weeks** to the first
mesh+indirect-count smoke test, benchmark mode, and textured/alpha-mask core-scene bring-up. **Phase 1:**
≈**50–70 renderer days** after phase 0, i.e. **12–18 weeks** for a single engineer on the full core scene
(previous 40–60 + alpha-mask, add-ons and culling consequences). **Phase 3** is feasible in principle via
compute ray query + root-data TLAS on all three rows (driver path proven), with graph integration, the
RT-pipeline `TraceRay` variant and renderer RT heap unskip still required. RDNA4's renderer build and full
working-tree test suite were verified on 2026-12-18 evening; its RT heap cases skip on AS=16 like the other
rows. RDNA4 is the performance host, while RDNA2/RDNA3 are correctness rows.

## 6. Recommended order and issue actions

The issues are now filed and the board updated (Muyo #397–#408; renderer #29–#34; #197/#144/#80 extended;
#144/#287 raised to P1; #197/#144 gained `api-change`; renderer #2 critical path `Yes`). The order below is the
recommendation recorded in the requirements doc.

1. **Record the matrix decision (M9 #401), fix G1 (#406) and apply the documents' corrections** — 3–6 days for
   M9, 1–2 for G1; no code risk. M9 unblocks planning and closes the binding floor before formats freeze.
2. **M12a (#404) barrier/view correctness fix** — 3–5 days; fixes a latent bug on the current tree and is a
   prerequisite for any multi-mip/KTX2 work, which is first-delivery scope.
3. **M1 first slice (#397)** — trivial mesh+fragment heap pipeline + GPU-written indirect count, validation
   clean on RADV RDNA2/RDNA3/RDNA4 (4–6 days). This is the first real proof that the geometry path can exist.
4. **M2 first slice (#197)** in parallel — device query pool + per-segment timestamps + async readback into a
   clearly scoped result (5–8 days); then full per-node/queue trace work.
5. **Scene/assets prerequisite track** in parallel — fetch manifest (#33), importer alpha-mask/GLB/doubleSided
   (#29), KTX2/BCn/mips/VRAM (#2/#30); G3 test with the first depth consumer.
6. **M3 reduced (#407)** — byte-exact heap struct probe on RADV + documented NVIDIA limitation (2–4 days), off
   the critical path.
7. **M5 AS spike → M4 tiers → M5 graph integration → M6 minimal contract** — spike is 1–2 days and is now
   proven at driver level for compute ray query on all three RADV rows; remaining spike work is the RT-pipeline
   `TraceRay` variant. M4 6–10 days; M5 6–10; M6-minimal 2–4. Fix #287 alongside M4.
8. **M7 (#144) and M8 (#80)** — M8 with M4; M7 independently for phase 2/5. **M13a (#405)** for
   blend/dynamic-bias when transparency/compositing starts; **M12a** before mipmapped textures (already step 2).
9. **M11 (#403), M12b (#404), M10a/M10b (#402)** — after measurement justifies them; M11 is the prerequisite
   for streaming, M10b only for CPU scale. State the single-thread boundary for M10b now if it is deferred.

**Issue actions (performed 2026-12-18):** created **#397** (M1), **#398** (M4), **#399** (M5), **#400** (M6),
**#401** (M9), **#402** (M10), **#403** (M11), **#404** (M12), **#405** (M13), **#406** (G1), **#407**
(M3-reduced), **#408** (hardware rows/setup); extended **#197**, **#144**, **#80**; added comments to **#19**,
**#287**, **#233**, **#262**, **#223**, **#238** and renderer **#18/#2**; created renderer **#29–#34**; raised
**#144/#287** to P1; set renderer **#2** critical path. Existing issues remain open; #383 can close; #265 is
closed history; renderer #4 (CI) is still open. `AGENTS.md` is stale on #22 (closed) and on CI exercising no
heap path; that is a Muyo docs follow-up outside this repository's edits.

## 7. Wording changes applied on 2026-12-18 (record)

The checklist below was the recommendation from the 2026-12-17 assessment; it is kept as a record of what was
applied to the working-tree documents on 2026-12-18.

**Muyo-Requirements.md**

- Header/matrix: revised to 2026-12-18; states the RADV RDNA2/RDNA3/RDNA4 matrix, RDNA4 performance host,
  RDNA2/RDNA3 correctness rows, Windows untested pending AMD Windows driver capability, NVIDIA relaxed, AMDVLK
  excluded, RDNA3.5 no hardware, the issue tracking, and that the three documents supersede the 2026-12-17
  assumptions. M3 moved to P1/conditional (NVIDIA-only, reduced to #407 + #233/#262); M5 acceptance RDNA2/
  RDNA3/RDNA4; M9 binding-matrix decision (#401); M11 reworded; M12 split (M12a P1 #404); M10 split; G1–G3
  added with G1 as a P0 row (#406).
- M1: corrected line 1808 and the "fails at pipeline creation" consequence; noted the existing roles/barriers,
  indirect loaders, shader compilation/reflection already working; required runtime mesh capability/verify,
  stage-aware PSODesc/cache and reflection-derived stages; dropped shader compilation rules from Muyo scope;
  acceptance rows RADV RDNA2/RDNA3/RDNA4; no RTX 30.
- M2: scoped explicitly to the timing half of #197; added device query-pool API + async readback; added per-node
  and whole-queue trace fields and the synchronous-sink issue; defined clock-domain/calibration and validity
  policy; single-family + dedicated-compute coverage; hardware rows RDNA2/RDNA3/RDNA4.
- M3: NVIDIA-only/reduced; #233 wording softened to "suspected"; RADV probe; flattening workaround + removal
  issue; no RTX 30 in Done-when; #233/#262 open.
- M4: added verify-caller-extension-features, ray-query dependencies, AS-read stage trap, #287, lazy
  cooperative matrix (#72), 16-bit storage/F16 vs `shaderInt16`; hardware cooperative-matrix rows RDNA2 absent,
  RDNA3/RDNA4 present.
- M5: AS-representation spike first; root-data BDA evidence on all three RADV rows; mapping fallback;
  RT-pipeline `TraceRay` variant still untested; no RTX 30/"both vendors"; #223/#238/renderer #18 open and
  outside current acceptance; keep #287.
- M6: phase-3 minimum = documented/tested host-owned AS contract; full graph-owned AS = P2 follow-up; G2
  persistent-resource constraint; AS-read stage depends on M4/M5.
- M7: resolve-pairing API, depth-resolve roles/modes, pipeline matching, D24S8 unsupported (use D32/D32S8),
  2/4/8x; alpha-to-coverage stays; sample mask/locations to M13.
- M8: four optional independent features; FSR/XeSS as motivation; unsupported-tier policy; cooperative matrix
  separate; all three RADV rows expose all four; #80.
- M9: binding matrix + heap-floor decision; RADV RDNA2/RDNA3/RDNA4 supported (Mesa 26.1+); Windows RDNA2
  untested pending AMD Windows driver capability (not permanently unsupported); AMDVLK excluded; NVIDIA
  relaxed; no second tier now; heap-less Build rejection test; #401.
- M10: split M10a/M10b; accept written single-thread boundary for M10b if deferred; TSan device-free/report-only;
  no CI TSan; #402.
- M11: retitled transfer-capable upload queue/topology; no transfer-only family on any RADV row (measured);
  selection order transfer-only → non-graphics transfer-capable family (RADV family 1) → graphics; same-family
  wait edge; cross-execution ownership; report topology/mode; dedicated-transfer-only row skipped loudly; #403.
- M12: corrected evidence (barriers hard-code mip0/layer0; multi-layer views VUID 04973; multi-mip attachments
  VUID 12486); split M12a (fix, 3–5 days, P1) and M12b (ranges/per-use views/hazard tracking, 8–14 days); KTX2/
  mip first-delivery dependency; #404.
- M13: explicit field list; #371 already applied existing fields; alpha-to-coverage stays with M7; sample
  mask/locations under M13; M13a pulled earlier for compositing; #405.
- Not Muyo requirements: added the Windows-pending/AMDVLK/NVIDIA note and the first-delivery KTX2/importer
  references.
- Suggested order and final acceptance updated: M9 decision + G1 + M1/M2 first slices; M3 reduced; M5 AS spike →
  M4 → M5 graph → M6 minimal; M7/M8/M12a/M13a; M10–M12 later. Acceptance rows are RADV RDNA2/RDNA3/RDNA4,
  RDNA4 performance, no llvmpipe acceptance, Windows pending; issue links throughout and a Tracking section.

**GPU-Driven-Renderer-Plan.md**

- Title/status updated to RADV RDNA2–RDNA4, revised 2026-12-18 against `7c1be21`/`d636ee7`, with the
  2026-12-17 and 2026-12-18 decisions and the issue links.
- §1 target: Vulkan 1.4 on RADV RDNA2/RDNA3/RDNA4; performance on RDNA4 GPU0; correctness/validation on all
  three; Windows pending; no RTX gate; alpha-mask/KTX2/mips in first-delivery scope.
- §2 table corrected: GPU culling test path exists (not wired); mesh compilation/reflection already work;
  base Sponza only in Downloads (measured counts); add-ons/Candles/Knight/Jungle/material lab absent; importer
  limits; eager RGBA8 ~4.5 GiB vs iGPU budgets; RT BDA evidence; measurement absent.
- §4.1–4.5: meshlet plan with measured 256v/256p/32 KiB limits; §4.4 Muyo needs = M1, M2, G1, M3-probe off
  critical path, M9, M12a, RT M4–M6; shader-compilation/reflection claim removed; G2/G3 added; §4.5 acceptance
  includes alpha-mask foliage and the textured core scene (clay is bring-up only), KTX2/BCn/mips/VRAM and
  importer/KTX2 issues as first-delivery prerequisites, RDNA2/RDNA3 correctness, RDNA4 performance, no RTX gate.
- §5 RT: two-vendor framing replaced by the RADV matrix; BDA root-data evidence on all three, mapping fallback,
  RT-pipeline variant untested, no passing heap-AS row, NVIDIA rows out of matrix; alpha-mask foliage in scope.
- §6 materials: KTX2/BCn/mips and alpha-mask moved earlier; material resolve/PBR stays phase 2; memory budget;
  issues.
- §7 scenes: core = Sponza Base + Ivy + Curtains + Trees with Candles as lighting variant; measured base counts;
  add-ons absent; fetch manifest #33 required; record actual counts; alpha-mask foliage required; Knight/Jungle
  later; material lab.
- §8 matrix: rewritten for measured RDNA2/RDNA3/RDNA4 rows, RDNA3.5 no hardware, Windows pending, NVIDIA
  relaxed, AMDVLK excluded, llvmpipe correctness only; RDNA4 user-space setup + `DRI_PRIME` pitfall + perf
  sanity; common AS=16/no transfer-only/cooperative-matrix/D24S8 facts; profilers/RenderDoc limitation; no
  renderer CI (#4).
- §9 blockers/decisions: Windows pending driver (not permanent exclusion/fallback); RT BDA leading + mapping
  fallback, no passing RADV RT row yet; mesh pipeline scoped M1; hardware resolved; assets/alpha-mask/KTX2 in
  scope and tracked; RDNA4 GPU1 busy; RDNA4 root install notes; M6 minimal; alpha-mask/KTX2 first delivery.
- §10 phases/gates: KTX2/BCn/mips/alpha-mask/asset fetch moved into phase 0/1; gates on RADV RDNA2/RDNA3/RDNA4,
  performance on RDNA4; M12a/G1 added; no RTX gate; phase-0 renderer ≈18–28 days, phase 1 ≈50–70 renderer days,
  Muyo phase 0 8–12 days + G1, phase 3 RT BDA.
- §11 sources and tracking table: RDNA3/RDNA4 hosts/probes, issues and decisions added.

**Muyo-Requirements-Feasibility.md**

- Status updated to "decision implemented, 2026-12-18"; only docs edited, issues created; issue map linked.
- §0 verdict updated: RDNA3/RDNA4 measured; RDNA4 performance host; Windows pending; NVIDIA relaxed; alpha-mask/
  KTX2 first-delivery scope; efforts updated (phase 0 renderer ≈18–28 days, phase 1 ≈50–70 renderer days; Muyo
  P0 ≈21–37 days; full M1–M13 105–185 unchanged except tracking; M12a/M13a pulled earlier; M6-minimum).
- §1: RDNA2 kept; RDNA3 replaced "review records only" with the measured row; RDNA4 row added with user-space
  setup, GPU selection pitfall, performance sanity and hardware identity; key probes updated (BDA all three,
  RT pipeline variant untested, direct `.Handle` mismatch, RT skip counts, baselines, cooperative-matrix
  assertion delta).
- §2 scope-change table rewritten for the 2026-12-18 decisions and tracked work.
- §3 per-requirement updated with issue numbers and rows; G1–G3, M2, M7, M9, M11, M12, M13 updated; renderer
  dependency section includes the alpha-mask/KTX2/mip/asset changes.
- §5 renderer dependency/envelope updated; §6 recommended order and issue actions marked as filed; §7 recast as
  applied changes; §8 resolved/remaining open items; §9 evidence index updated.

**README.md**

- Added one link line for this feasibility report in the "Renderer plan" section; the existing plan/requirements
  links from the earlier diff are unchanged.

**Remaining open items (not resolved by this pass):**

- Windows AMD driver capability (heap availability on RX 6000) — untested; the matrix records the row as
  pending, not permanently unsupported.
- RDNA4 system-wide install (root): system Mesa 26.3.2 + libdrm 2.4.134 + libLLVM21 are installed; remaining
  are SDK/loader/validation 1.4.363 system-wide (or a wrapper), `libxkbcommon-dev` (plus optional Wayland/XCB
  dev packages), persistent `DRI_PRIME`, and a display session for the GUI app; the renderer rebuild is
  verified (2026-12-18 evening).
- RDNA4 GPU1 is busy with another workload (~34 GB VRAM in use); only GPU0 is usable, so no multi-GPU runs until the user frees it.
- RT-pipeline `TraceRay` root-data variant is untested; there is no passing heap-AS RT row, and the renderer RT
  heap cases skip on all three RADV rows.
- M11's dedicated-transfer-only acceptance row has no hardware on any RADV row; it is a loudly skipped case.
- RDNA3.5 has no hardware; whether NVIDIA rows return to acceptance is open.
- M6 full graph-owned AS (P2 follow-up) and M10b parallel recording stay deferred unless needed.
- RDNA4 renderer rebuild reproducibility is now verified for the 2026-12-18 working-tree snapshot; the GUI app
  was not run on RDNA4 (no X11/Wayland display in the SSH session).
- `AGENTS.md` notes from the earlier audit (#22 closed; CI/heap wording) remain a Muyo docs follow-up.

## 8. Open decisions

**Resolved 2026-12-18**

1. **RDNA3 row:** `qgu-mini-builder` (Radeon 740M / RADV PHOENIX2) is the RDNA3 row and was measured directly;
   no separate discrete RX 7000 card is required for the correctness row.
2. **RDNA4 row and performance host:** `qgu-big-brain` (2× AMD Radeon AI PRO R9700, GPU0 `0000:03:00.0`) is
   the RDNA4 row and the preferred performance host; GPU1 is busy and untouched. System Mesa is now 26.3.2;
   with SDK/loader/VVL 1.4.363 under `~/local`, the 2026-12-18 working-tree snapshot rebuilt and passed its full
   tests on GPU0; a system-wide SDK/dev-package install still needs root.
3. **RDNA2 row:** `qgu-z13` (680M) remains the RDNA2 correctness/validation row; performance claims use RDNA4
   GPU0 (and RDNA2/RDNA3 only as relative A/B).
4. **Windows:** untested pending AMD Windows driver capability; not declared permanently unsupported; no
   fallback tier approved now. **AMDVLK** excluded by the heap floor; **NVIDIA** relaxed/outside current
   acceptance with issues kept open; **RDNA3.5** no hardware.
5. **First-delivery scope:** alpha-mask and KTX2/BCn/mips/VRAM are in scope ("make features complete first");
   clay/base Sponza is bring-up only; the scene fetch manifest is required.
6. **Issue and doc updates:** issues created, board updated, and the three planning documents updated; only docs
   changed.

**Remaining open items**

1. **Windows AMD driver capability:** does the AMD Windows driver expose `VK_EXT_descriptor_heap` on RX 6000?
   If it never does, the matrix records Windows RDNA2 as excluded and the fallback-tier question reopens;
   until then it is pending, not excluded.
2. **RDNA4 system-wide install/root:** system Mesa 26.3.2 is installed; still root-level: Vulkan SDK/loader/VVL
   1.4.363 system-wide (or a wrapper sourcing it), `libxkbcommon-dev` (GLFW Wayland) and optional XCB/Wayland
   dev packages, persistent `DRI_PRIME` for the job account; a display session for the GUI app.
3. **RDNA4 GPU1 availability:** currently busy with another workload (~34 GB VRAM in use); only GPU0 may be used.
4. **RT-pipeline `TraceRay` variant:** unproven on all three rows; the direct `.Handle` heap AS path is
   mismatched; a passing heap-AS RT row and renderer RT heap unskip are still required before phase 3.
5. **M11 dedicated-transfer-only test:** no transfer-only family on any RADV row; the test stays a loudly
   skipped case unless hardware appears.
6. **RDNA3.5 hardware:** no host; remains outside the matrix.
7. **Whether NVIDIA rows return:** #233/#262/#223/#238/renderer #18 stay open; if NVIDIA returns, M3's root
   cause and M5's direct-AS/RT rows reopen.
8. **M6 full graph-owned AS / M10b parallel recording:** deferred P2 follow-ups; M6-minimum and a written
   single-thread M10b boundary are the near-term answers.
9. **RDNA4 GUI app run** (no display session; tests and `muyo_assetc` verified) and **`AGENTS.md`/Muyo docs
   updates** (#22 closed, CI/heap wording) remain follow-ups outside this repo's working-tree edits.

## 9. Evidence index

`/tmp/feasibility/...` paths below are on the author's audit host (`qgu-z13`); the measured summaries are
repeated in §1 and on Muyo [#408](https://github.com/v3c70r/Muyo/issues/408), and the raw files are not part of
this repository.

- **Detailed audit reports (2026-12-17):** M1–M3, M4–M8, M9–M13, renderer, hardware/driver and GitHub-state
  reports; raw logs include the RDNA2 capability probe, Muyo Debug/RT runs, renderer default/RT runs, and the
  RDNA2 BDA TLAS probes. Files: `/tmp/feasibility/muyo-m1-m3.md`, `muyo-m4-m8.md`, `muyo-m9-m13.md`,
  `renderer.md`, `hardware.md`, `issues.md`; raw evidence under `/tmp/feasibility/hw/`.
- **RDNA3 row (2026-12-18):** `/tmp/feasibility/hw/rdna3.md` plus raw logs under `/tmp/feasibility/hw/rdna3/`
  and remote `~/work/` on `qgu-mini-builder`: capability probe (`probe-radv.txt`), vulkaninfo JSON/text,
  cooperative-matrix probe (14 sets), normal and heap-flagged BDA probe logs, Muyo build/test logs, renderer
  default/RT-subset/RT-full logs, exact remote scripts.
- **RDNA4 row (2026-12-18):** `/tmp/feasibility/hw/rdna4.md` plus raw logs under `/tmp/feasibility/hw/rdna4/`
  and remote `~/work/` on `qgu-big-brain`: `probe.out`, `vulkaninfo-*`, `hardware-identity.txt`, BDA probes
  (`asprobe.out`, `heap_asprobe.out`), Muyo build/test logs, renderer RT subset logs, `perfprobe.out`,
  `setup/env.sh` and manifests.
- **RDNA4 system-stack rebuild/test (2026-12-18 evening):** `/tmp/feasibility/hw/rdna4/verify/summary.md`,
  `verify/env-verify.sh` and `verify/logs/` (`wip-config.log`, `wip-build.log`, `wip-tests-rdna4.{out,err}`,
  `wip-config-rt.log`, `wip-build-rt.log`, `wip-tests-rt-rdna4.{out,err}`, `probe-system-26.3.2.txt`,
  `asprobe-system-26.3.2.txt`, `muyo-*-system-26.3.2.{out,err}`); remote `~/work/renderer-wip/` (snapshot build
  trees), `~/work/logs/`, `~/local/devdeps/root` (user-space `libxkbcommon-dev`). Snapshot: base `7c1be21` +
  uncommitted WIP, diff sha256 `c83fb36bb2c7eafea8829b187dc9ef61473bce0092ad2bcba0a10bb9d17f2e52`.
- **Issue/board record (2026-12-18):** `/tmp/feasibility/issues-created.md`, `/tmp/feasibility/*-final.md`
  (18 issue bodies), `/tmp/feasibility/comments/`, `board-after.json`; 18 new issues + board items, 11 anchor
  comments.
- **Reproducible commands:**
  - RDNA2: `DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1`, `source /home/qgu/Tools/VulkanSDK/1.4.363.0/setup-env.sh --set-dep-ld`;
    Muyo `d636ee7` Debug default and `-DFEATURE_RAY_TRACING=ON`; `./tests`, `./rg_tests`; renderer `7c1be21`
    default and RT subsets; BDA probe with `(RaytracingAccelerationStructure)push.tlasAddress`, normal and
    heap-flagged null-layout pipeline.
  - RDNA3: `ssh qgu@192.168.0.226`; `source /home/qgu/tools/1.4.363.1/setup-env.sh`;
    `DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1` (parity only); `probe RADV`, `coopmat RADV`, `asprobe`,
    `heap_asprobe`; remote Muyo and renderer scripts (default + RT).
  - RDNA4: `ssh qgu@192.168.0.92`; system Mesa 26.3.2; `source ~/work/renderer-wip/env-verify.sh` (SDK
    loader/VVL 1.4.363, `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json`,
    `DRI_PRIME=pci-0000_03_00_0!`, `AMD_VULKAN_ICD=AMDVLK` exported but a no-op); `probe_rdna4`,
    `asprobe_rdna4`, `heap_asprobe_rdna4`; Muyo default/RT builds and tests; renderer WIP
    `cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DFETCHCONTENT_SOURCE_DIR_CATCH2=... -DFETCHCONTENT_SOURCE_DIR_VMA=...`,
    `cmake --build build --target tests muyo_assetc helloVulkan -j$(nproc)`, `./build/tests`; RT: `-B build-rt
    -DFEATURE_RAY_TRACING=ON`; `muyo_assetc --inspect` on the four core packages.
- **Repo records:** Muyo `docs/DescriptorHeap-Bindless-Design.md` (D1/D11, §15–17); Muyo issues #397–#408,
  #197, #144, #80, #223, #238, #287, #19, #233, #262, #72, #303, #183, #83; renderer #2, #4, #18, #29–#34;
  PR reviews #344/#383 (historical RDNA3 review rows) and renderer #27/#28.
- **Issue map (2026-12-18):** M1 [#397](https://github.com/v3c70r/Muyo/issues/397); M2
  [#197](https://github.com/v3c70r/Muyo/issues/197); M3 [#407](https://github.com/v3c70r/Muyo/issues/407)
  (+[#233](https://github.com/v3c70r/Muyo/issues/233)/[#262](https://github.com/v3c70r/Muyo/issues/262));
  M4 [#398](https://github.com/v3c70r/Muyo/issues/398) (+[#287](https://github.com/v3c70r/Muyo/issues/287));
  M5 [#399](https://github.com/v3c70r/Muyo/issues/399) (+[#223](https://github.com/v3c70r/Muyo/issues/223)/[#238](https://github.com/v3c70r/Muyo/issues/238)/
  renderer [#18](https://github.com/v3c70r/muyo-renderer/issues/18); [#19](https://github.com/v3c70r/Muyo/issues/19) related);
  M6 [#400](https://github.com/v3c70r/Muyo/issues/400); M7 [#144](https://github.com/v3c70r/Muyo/issues/144);
  M8 [#80](https://github.com/v3c70r/Muyo/issues/80); M9 [#401](https://github.com/v3c70r/Muyo/issues/401);
  M10 [#402](https://github.com/v3c70r/Muyo/issues/402); M11 [#403](https://github.com/v3c70r/Muyo/issues/403);
  M12 [#404](https://github.com/v3c70r/Muyo/issues/404); M13 [#405](https://github.com/v3c70r/Muyo/issues/405);
  G1 [#406](https://github.com/v3c70r/Muyo/issues/406); hardware rows/setup [#408](https://github.com/v3c70r/Muyo/issues/408).
  Renderer: alpha-mask/importer [#29](https://github.com/v3c70r/muyo-renderer/issues/29); mips/lazy/VRAM
  [#30](https://github.com/v3c70r/muyo-renderer/issues/30); KTX2 [#2](https://github.com/v3c70r/muyo-renderer/issues/2);
  meshlet compiler [#31](https://github.com/v3c70r/muyo-renderer/issues/31); benchmark [#32](https://github.com/v3c70r/muyo-renderer/issues/32);
  assets [#33](https://github.com/v3c70r/muyo-renderer/issues/33); phase-1 tracker [#34](https://github.com/v3c70r/muyo-renderer/issues/34);
  CI [#4](https://github.com/v3c70r/muyo-renderer/issues/4).
- **Known limits of this assessment:** all three rows are RADV Linux only — no Windows, NVIDIA, RDNA3.5 or
  AMDVLK hardware rows; BDA path proven only for compute ray query (not RT-pipeline `TraceRay` or Muyo graph
  integration); no passing heap-AS RT row; no mesh draw executed on any row; GPU1 busy; all baselines are
  Debug builds; RDNA4 GUI app not run (no display), though the full renderer test suite and `muyo_assetc` were
  built and verified on RDNA4 from the working-tree snapshot; RDNA4 system-wide SDK/VVL install still needs
  root; effort ranges exclude review latency; the verified working-tree work (meshlet compiler/package, asset
  fetch, texture/mip/importer changes; renderer #29/#30/#31/#33) is not committed or landed on `main`
  (`7c1be21`).
