#pragma once
/// @file
/// @brief Join imported glTF scenes to compiled `.muyomesh` packages for the meshlet path.
///
/// The scene graph owns node transforms and materials; the package owns meshlets and source-mesh ids.
/// This helper maps each opaque geometry submesh's `(source file, glTF mesh, primitive)` back to the
/// package mesh that came from the same primitive and adds one `MeshletScene` instance per submesh,
/// using the world matrix `GatherDrawLists()` computed for that node. Transparent submeshes are skipped
/// until the alpha/transparency pass exists.

#include <cstdint>
#include <span>
#include <string>

#include "MeshletScene.h"
#include "Scene.h"

namespace Muyo
{
struct MeshletSceneLoadStats
{
    uint32_t packageCount = 0;
    uint32_t instanceCount = 0;
    uint32_t meshletCount = 0;
    uint32_t candidateCount = 0;
    /// Transparent submeshes on opaque or transparent draw-list nodes that were omitted (nodes that only
    /// appear in the opaque list contribute their transparent submeshes; transparent-only nodes are
    /// counted from the transparent list).
    uint32_t skippedTransparentSubmeshes = 0;
};

/// Populate `scene` from the loaded packages and the opaque draw list.
///
/// @param scene Scene to add packages/instances to; must not have been uploaded yet.
/// @param packagesBySourceFile One package per loaded scene file, indexed by
///        `Submesh::GetSourceFileIndex()`; every null entry is rejected.
/// @param drawLists Result of `SceneManager::GatherDrawLists()` (world matrices and per-object data set).
/// @param sourceLabels Optional file paths/names for error messages, indexed like `packagesBySourceFile`.
/// @throws std::runtime_error when a submesh has no source identity, its package is absent, the package
///         was compiled from a different source file (header source hash mismatch when both sides carry
///         one), the package
///         has no mesh for its `(sourceMeshIndex, sourcePrimitiveIndex)`, or a package duplicates a source id.
///         All join validation happens before the scene is mutated; if a later `AddPackage`/`AddInstance`
///         check throws, the caller must discard the scene.
MeshletSceneLoadStats LoadMeshletSceneFromDrawLists(MeshletScene& scene,
                                                    std::span<const Assets::MeshPackage* const> packagesBySourceFile,
                                                    const DrawLists& drawLists,
                                                    std::span<const std::string> sourceLabels = {});
}  // namespace Muyo
