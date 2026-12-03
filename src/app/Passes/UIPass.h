// The UI pass: composites the debug overlay's ImGui draw data over the lighting output.
//
// Split out of src/app/helloVulkan.cpp; the node declaration and its execute callback are unchanged.
// The overlay is host-side (it owns the ImGui context and builds the draw data); this pass only
// records the draws. The texture ids below are the contract between the overlay's textureId hook
// (which the app wires in the frame loop) and the draw commands this pass interprets.

#pragma once
#include <imgui.h>

#include <cstdint>

#include "RenderGraph/RenderGraphBuilder.h"

namespace Muyo
{
class DebugUIOverlay;

// The UI node's draw data carries these ids; 0 is the font, 1 the environment-map preview.
inline constexpr ImTextureID kFontTextureId = 0;
inline constexpr ImTextureID kEnvMapTextureId = 1;

/// What the UI node needs beyond its imported resources.
struct UIPassCreateInfo
{
    DebugUIOverlay* pOverlay = nullptr;  ///< Draw-data source; must outlive the graph.
    uint32_t samplerIndex = 0;           ///< Heap index of the clamp sampler (font and env preview).
};

/// Declare the UI node on `builder`. Font, EnvMap, UIVertices, UIIndices and Composite must already
/// be declared/imported; Composite is read-write here because the pass blends over the lighting.
void AddUIPass(RenderGraph::RenderGraphBuilder& builder, const UIPassCreateInfo& createInfo);
}  // namespace Muyo
