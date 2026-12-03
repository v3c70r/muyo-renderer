// Resource handles and node names shared by the app's render pipeline and its pass files.
//
// The graph identifies everything by string (RenderGraphResourceHandle.h). Before the split every
// spelling lived in one file; now the pipeline imports/declares a handle and a pass file uses it, so
// the names live here once and a typo is a compile error rather than a "resource not declared" throw
// at Build(). The spellings are the graph's contract with the trace page and the headless tests'
// equivalents - do not "fix" the lowercase b in GbufferMetalnessTranslucency.

#pragma once

namespace Muyo::GraphNames
{
// Imported resources (owned by the app or the resource managers, not the graph).
inline constexpr const char* kFont = "Font";
inline constexpr const char* kEnvMap = "EnvMap";
inline constexpr const char* kUIVertices = "UIVertices";
inline constexpr const char* kUIIndices = "UIIndices";
inline constexpr const char* kSceneVertices = "SceneVertices";
inline constexpr const char* kSceneIndices = "SceneIndices";
inline constexpr const char* kPerObjData = "PerObjData";
inline constexpr const char* kSubmeshMaterials = "SubmeshMaterials";
inline constexpr const char* kGBufferMaterials = "GBufferMaterials";
inline constexpr const char* kTextureTable = "TextureTable";
inline constexpr const char* kDrawCommands = "DrawCommands";
inline constexpr const char* kLightCount = "LightCount";
inline constexpr const char* kLightData = "LightData";
inline constexpr const char* kPresent = "Present";

// Graph-owned targets. The GBuffer pass declares the first five, the lighting pass Composite.
inline constexpr const char* kGBufferPositionAO = "GBufferPositionAO";
inline constexpr const char* kGBufferAlbedoTransmittance = "GBufferAlbedoTransmittance";
inline constexpr const char* kGBufferNormalRoughness = "GBufferNormalRoughness";
inline constexpr const char* kGbufferMetalnessTranslucency = "GbufferMetalnessTranslucency";
inline constexpr const char* kGBufferDepth = "GBufferDepth";
inline constexpr const char* kComposite = "Composite";

// Node names, as AddDependency and the trace page see them.
inline constexpr const char* kGBufferNode = "GBUFFER";
inline constexpr const char* kLightingNode = "LIGHTING";
inline constexpr const char* kUINode = "UI";
inline constexpr const char* kFinalNode = "Final";
}  // namespace Muyo::GraphNames
