# Meshlet package format (`.muyomesh`, v1)

Status: implemented in the working tree, 2026-12-18. `muyo_assetc` writes v1 and the renderer's
`Muyo::Assets` loader reads it. The package is **not yet consumed by the GPU mesh pipeline**; the
runtime still imports glTF geometry directly (see [`AssetPipeline.md`](AssetPipeline.md)).

The authoritative field layout is [`src/Assets/MeshPackage.h`](../src/Assets/MeshPackage.h); this
document records the contract the tests hold the codec to.

## 1. What a package owns

glTF remains the source of node transforms, materials and texture references. A package owns the GPU
geometry layout:

- one **compiled mesh per glTF primitive** (so a glTF mesh with 28 primitives produces 28 meshes), with
  a single material per mesh — no meshlet crosses a material boundary;
- the decoded global vertex and index streams, kept as ordinary streams for material fetch and BLAS
  construction rather than replaced by the meshlet encoding;
- one `MeshletRecord` per meshlet with its vertex range, triangle bytes, bounding sphere and normal
  cone, plus the owning mesh/material and alpha/double-sided flags;
- the decoded meshlet vertex-index array and three-byte meshlet-local triangle array.

A glTF primitive with no material gets `materialIndex = 0xFFFFFFFF`. `sourceMeshIndex` and
`sourcePrimitiveIndex` let a scene importer recover the glTF mapping.

## 2. File layout

All integers are little-endian. Every structure is a fixed-layout C++ aggregate with a `static_assert`
on its size; the loader `memcpy`s the header and record arrays, so the format does not rely on
compiler-chosen packing. A build on a big-endian host is rejected at compile time.

```
offset 0    MeshPackageHeader                 128 bytes
offset 128  MeshPackageSection[6]             192 bytes (6 * 32)
offset 320  section 0 payload                 (16-byte aligned; each next section aligned to 16)
...
            final padding to a 16-byte file size multiple
```

`sectionDataOffset` must equal 320. Section offsets are absolute, 16-byte aligned, and ordered/laid
out without overlap. Section ids are 1–6, present exactly once. The loader accepts sections in any
physical order as long as the layout checks pass, and rejects holes, overlaps or a file size that does
not match the final aligned section end.

### 2.1 Header (`MeshPackageHeader`, 128 bytes)

| Field | Meaning |
| --- | --- |
| `magic[8]` | `MUYOMSH\0` |
| `formatVersion` | `1`; a loader rejects any other value by name |
| `toolMajor`, `toolMinor`, `toolPatch` | compiler version (`1.0.0` now), independent of format version |
| `vertexCodecVersion`, `indexCodecVersion` | meshoptimizer codec versions pinned by this file (1 now) |
| `meshletMaxVertices`, `meshletMaxTriangles` | meshlet profile maximum; every record respects it |
| `sectionCount` | `6` |
| `materialCount` | glTF material count; valid material indices are below it |
| `meshCount`, `meshletCount` | record counts in their sections |
| `flags` | format-wide flags; must be 0 in v1 |
| `builderFlags` | partition-builder settings: bits 0–1 mode (`0` Flexible, `1` Spatial); bits 8–11 `optimizeLevel`; other bits must be zero |
| `vertexCount`, `indexCount`, `triangleCount` | decoded stream counts; `triangleCount = indexCount / 3` |
| `meshletVertexCount`, `meshletTriangleCount` | decoded meshlet-array counts |
| `sourceHash` | FNV-1a 64 of the source file bytes plus the loaded glTF buffer data; provenance only |
| `contentHash` | FNV-1a 64 of the whole file with this field's 8 bytes skipped; checked before any section decode |
| `sectionDataOffset` | 320 for v1 |

`builderFlags` makes A/B packages self-describing: a Flex and a Spatial run at the same profile would
otherwise be distinguishable only by their payload. The tool's `--inspect` prints both settings.
The optimize level is 0–9; the compiler's constructor default is 3.

### 2.2 Sections

| Id | Name | Payload | `count` |
| --- | --- | --- | --- |
| 1 | `Vertices` | meshoptimizer vertex-codec stream of `MeshPackageVertex` (level 2, codec v1) | vertex count |
| 2 | `Indices` | meshoptimizer index-codec stream of `uint32` global indices | index count |
| 3 | `Meshes` | raw `MeshRecord[]` | mesh count |
| 4 | `Meshlets` | raw `MeshletRecord[]` | meshlet count |
| 5 | `MeshletCodecOffsets` | raw `MeshletCodecOffset[]` | meshlet count |
| 6 | `MeshletEncoded` | concatenated `meshopt_encodeMeshlet` blobs | meshlet count |

Section payloads are compressed at rest except the fixed record arrays (mesh/meshlet records and the
codec-offset table). The loader decodes vertices, indices and each meshlet in one pass and then runs
the same structural validation the serializer runs.

## 3. Records

### 3.1 `MeshPackageVertex` (72 bytes)

| Offset | Field | Meaning |
| --- | --- | --- |
| 0 | `position[3]` | local-space XYZ |
| 12 | `normal[3]` | XYZ normal |
| 24 | `tangent[4]` | XYZ + handedness W; zero when the source has no `TANGENT` |
| 40 | `color[4]` | RGBA; opaque white when the source has no `COLOR_0` |
| 56 | `uv0[2]` | `TEXCOORD_0`; zero when absent |
| 64 | `uv1[2]` | `TEXCOORD_1`; zero when absent |

The compiler accepts float, non-interleaved or interleaved accessors (`byteStride`), uint8/uint16/uint32
indices, indexed or non-indexed triangle lists, and `COLOR_0` as float or normalized unsigned byte/short.
It rejects sparse accessors, morph targets, non-triangle primitives, missing `POSITION`/`NORMAL`, and
out-of-range indices, naming the glTF mesh and primitive.

### 3.2 `MeshRecord` (64 bytes)

`firstIndex`, `indexCount`, `vertexOffset`, `vertexCount`, `meshletOffset`, `meshletCount`,
`materialIndex`, `sourceMeshIndex`, `sourcePrimitiveIndex`, `flags`, `bounds` (`MeshPackageAabb`,
24 bytes: local min/max).

The mesh's index range refers to the decoded global index buffer and its vertex range to the decoded
global vertex buffer. Vertices are appended per primitive: a primitive contributes all vertices in its
`POSITION` accessor, including vertices the index list does not reference. This keeps the ordinary
stream a direct copy of the source primitive, at some duplicate-vertex cost between primitives and
across glTF meshes.

### 3.3 `MeshletRecord` (72 bytes)

`vertexOffset`, `triangleOffset`, `vertexCount`, `triangleCount`, `meshIndex`, `materialIndex`,
`flags`, `bounds` (44 bytes: sphere centre/radius, normal-cone apex/axis/cutoff).

- `vertexOffset` indexes `meshletVertexIndices`, which stores **global** package vertex ids.
- `triangleOffset` is a byte offset into `meshletTriangles`; three bytes per triangle are
  meshlet-local vertex ids (`0 .. vertexCount-1`).
- `materialIndex`/`flags` are copied from the owning mesh and validated against it.
- `bounds` is exactly `meshopt_Bounds`; the cone is only used for backface/conservative culling when
  `DoubleSided` is clear.

The profile default is **64 vertices / 126 triangles**. The compiler also accepts 32/32, 64/64 and
128/256 through `--meshlet-vertices`/`--meshlet-triangles`; every meshlet is validated against the
profile on load. The issues' 128/256 profile is the meshoptimizer codec/GPU limit (both counts are
capped at 256 by the meshlet codec).

### 3.4 Mesh flags

`MeshFlag` bits are recorded on both the mesh and each of its meshlets:

| Bit | Flag | Meaning |
| --- | --- | --- |
| 0 | `DoubleSided` | glTF `doubleSided`; normal-cone culling must be off |
| 1 | `AlphaMask` | glTF `alphaMode == "MASK"`; alpha-tested, not a solid occluder |
| 2 | `AlphaBlend` | glTF `alphaMode == "BLEND"`; transparent |

The flags are metadata for the mesh/visibility path; the compiler does not reorder primitives into
separate opaque/masked/blend arrays. Meshes are already material-homogeneous and can be bucketed by
these flags by a consumer. `muyo_assetc` also does not convert a material between alpha modes.

## 4. Compression and determinism

- Vertices use `meshopt_encodeVertexBufferLevel(..., level 2, version 1)` over the 72-byte stride.
- Indices use `meshopt_encodeIndexBuffer`.
- Each meshlet is encoded with `meshopt_encodeMeshlet`; `MeshletCodecOffsets` gives its byte range.
- Mesh/meshlet records and bounds are stored raw. This is deliberate for the first delivery: the
  loader decodes everything, and the structure stays inspectable.
- There are no timestamps, host paths, or uninitialized padding bytes in the file. Two compiles of the
  same source bytes with the same options produce byte-identical packages (covered by the suite).
  Changing the profile, mode or optimize level changes `builderFlags` and/or the payload.

Measured compression for base Sponza (64v/126t, Flex, optimize 3): 2,049,137 vertices × 72 B plus
11,241,054 indices × 4 B before meshlet data, written as **96,999,184 bytes** for the whole package
with 41,370 meshlets. The package is not committed; see [`AssetPipeline.md`](AssetPipeline.md) for the
fetch/compile commands and the core-scene fingerprint.

## 5. Loader rejection contract

`ParseMeshPackage` throws `std::runtime_error` with a named reason before returning a package. It
checks, in addition to the layout rules above:

- magic, format version, codec versions, header flags, builder flags and optimize range;
- content hash over the entire file with its own field skipped (so truncation or a one-byte edit is
  rejected before decode);
- section count, ids, uniqueness, alignment, bounds, ordering, gaps and final aligned file size;
- header counts equal section counts and fixed-record section sizes equal `count * sizeof(record)`;
- meshoptimizer vertex/index/meshlet decode return values and codec-table ranges;
- every index in range; mesh and meshlet ranges inside their arrays; meshlet material/flags equal the
  owning mesh; material indices below `materialCount`; finite bounds, valid AABB, valid sphere/cone;
  meshlet triangle bytes/sums and vertex sums equal their arrays; triangles reference local vertices
  inside the meshlet;
- `MeshletRecord::meshIndex` in range and `vertexCount`/`triangleCount` inside the profile.

`LoadMeshPackage` additionally names the file path on open/read failure.

## 6. Versioning

- A change to field meaning or layout increments `formatVersion`; the loader refuses other versions
  rather than guessing. `toolMajor/Minor/Patch` describe the compiler, not the file format.
- `codecVersion` fields pin the meshoptimizer stream formats. A future encoder may write a higher
  version; the v1 loader rejects a newer codec version.
- Adding flags requires a format version bump unless the loader is changed to accept them; unknown flag
  bits are rejected, not ignored.
- The source hash is provenance only and is not recomputed by the loader (the source is not in the
  package).
