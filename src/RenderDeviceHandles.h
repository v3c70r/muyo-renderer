#pragma once

namespace Muyo
{
class VkRenderDevice;
class VkMemoryAllocator;

namespace RenderGraph
{
class IGraphResourceAllocator;
}

namespace Detail
{
/// The slots behind the renderer's host-owned device handles.
///
/// Function-local statics in inline functions rather than globals in a translation unit: the renderer is a
/// static library, and this keeps one instance program-wide without adding a source file for the host to
/// rebuild.
/// @return The device slot the host publishes into.
inline VkRenderDevice*& RendererDeviceSlot()
{
    static VkRenderDevice* pDevice = nullptr;
    return pDevice;
}
/// @return The memory allocator slot the host publishes into.
inline VkMemoryAllocator*& RendererMemoryAllocatorSlot()
{
    static VkMemoryAllocator* pAllocator = nullptr;
    return pAllocator;
}
/// @return The graph allocator slot the host publishes into.
inline RenderGraph::IGraphResourceAllocator*& RendererGraphAllocatorSlot()
{
    static RenderGraph::IGraphResourceAllocator* pAllocator = nullptr;
    return pAllocator;
}
}  // namespace Detail

/// The device the renderer host owns.
///
/// Muyo #324 removed the process-wide `VkRenderDevice` and `VkMemoryAllocator` from `muyo_device`: a
/// consumer constructs and owns both and passes them through `RenderGraphServices` (Muyo issue #383).
/// The app and the test fixture own one of each, and the renderer's resource managers and helpers keep
/// receiving them through these handles rather than through a library global. The handles point at
/// objects the host owns; the host publishes them after construction and clears them before the objects
/// die.
///
/// @return The host-owned device, or nullptr before the host publishes one.
inline VkRenderDevice* GetRendererDevice() { return Detail::RendererDeviceSlot(); }
/// @return The host-owned memory allocator, or nullptr before the host publishes one.
inline VkMemoryAllocator* GetRendererMemoryAllocator() { return Detail::RendererMemoryAllocatorSlot(); }
/// @return The graph resource allocator built on the host's device and memory allocator, or nullptr
///         before the host publishes one.
inline RenderGraph::IGraphResourceAllocator* GetRendererGraphAllocator()
{
    return Detail::RendererGraphAllocatorSlot();
}

/// Publish the host-owned device for the renderer's device consumers.
/// @param pDevice Device the host owns; may be nullptr to clear the handle.
inline void SetRendererDevice(VkRenderDevice* pDevice) { Detail::RendererDeviceSlot() = pDevice; }
/// Publish the host-owned memory allocator for the renderer's resource consumers.
/// @param pAllocator Allocator the host owns; may be nullptr to clear the handle.
inline void SetRendererMemoryAllocator(VkMemoryAllocator* pAllocator)
{
    Detail::RendererMemoryAllocatorSlot() = pAllocator;
}
/// Publish the graph resource allocator for the renderer's graph services.
/// @param pAllocator Allocator the host owns; may be nullptr to clear the handle.
inline void SetRendererGraphAllocator(RenderGraph::IGraphResourceAllocator* pAllocator)
{
    Detail::RendererGraphAllocatorSlot() = pAllocator;
}
}  // namespace Muyo
