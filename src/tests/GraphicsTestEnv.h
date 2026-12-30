#pragma once
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "Debug/Validation.h"
#include "Material.h"
#include "MeshResourceManager.h"
#include "PerObjResourceManager.h"
#include "RenderDeviceHandles.h"
#include "RenderGraph/RenderGraphBuilder.h"
#include "RenderGraph/RenderGraphResources.h"
#include "RenderResourceManager.h"
#include "SamplerManager.h"
#include "SceneManager.h"
#include "VkExtFuncsLoader.h"
#include "VkGraphResourceAllocator.h"
#include "VkMemoryAllocator.h"
#include "VkRenderDevice.h"

namespace Muyo
{
/// Restores a graph-owned image from TRANSFER_SRC_OPTIMAL after an out-of-graph readback.
///
/// Muyo's cross-execution state preserves the layout the graph left an image in. An immediate
/// readback that leaves a graph-owned image in TRANSFER_SRC_OPTIMAL would make the next execution
/// of the same builder submit its draws against the wrong layout; putting the caller-stated layout
/// back keeps the readback layout-neutral. The destination is ALL_COMMANDS because the next graph
/// use is not known here.
inline void RestoreImageLayoutAfterReadback(VkCommandBuffer cmdBuf, VkImage image, VkImageAspectFlags aspect,
                                            VkImageLayout layout)
{
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = layout;
    barrier.image = image;
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmdBuf, &dependency);
}

// RAII graphics environment
class GraphicsTestEnv
{
public:
    /// A construction step a test can force to fail, to exercise cleanup of a partially built environment.
    ///
    /// Test-only seam (#278). A fixture whose constructor throws never runs its destructor, so these are
    /// the failure points the teardown has to survive. `DeviceCreation` uses the real unsupported-extension
    /// check in `CreateDevice`; nothing in the device or graph code is made throwable for a test.
    enum class ConstructionFailure
    {
        None,
        DeviceCreation,       ///< `CreateDevice` throws before a logical device exists.
        AfterDeviceCreation,  ///< The constructor throws once the device exists, before any pool or manager.
    };

    /// Arms the seam for the next construction, which consumes it. Test-only.
    static void FailNextConstructionForTest(ConstructionFailure failure) { s_nextConstructionFailure = failure; }

    /// @param bRequestMeshShader Request `VK_EXT_mesh_shader` (meshShader only, taskShader off) when the
    ///        device reports the feature. Off by default: the stage-filter test asserts the default
    ///        fixture's device has no mesh stage, and only mesh-pipeline tests need the tier.
    explicit GraphicsTestEnv(bool bRequestMeshShader = false) : m_bRequestMeshShader(bRequestMeshShader)
    {
        // The destructor does not run when a constructor throws, so a failure after the instance, surface or
        // device exists has to tear down here instead of leaking it (#278).
        const ConstructionFailure failure = s_nextConstructionFailure;
        s_nextConstructionFailure = ConstructionFailure::None;
        try
        {
            Initialize(failure);
        }
        catch (...)
        {
            Destroy();
            throw;
        }
    }

    ~GraphicsTestEnv() { Destroy(); }

    /// @return The headless surface the device was created with, or `VK_NULL_HANDLE` where the loader
    ///         offers no `VK_EXT_headless_surface`. The frame-sync tests create a swapchain against it;
    ///         a test that needs it must state its scope rather than pass quietly on a machine without.
    VkSurfaceKHR GetHeadlessSurface() const { return m_surface; }

    /// @return True when this run has a headless surface, so a present-path test can run at all.
    bool HasHeadlessSurface() const { return m_surface != VK_NULL_HANDLE; }

    /// @return The physical device the first environment in this process selected, or empty before one.
    ///
    /// `VkRenderDevice` pins the physical device by name (#141) and falls back to enumeration order when the
    /// pinned device is no longer enumerated (#157). A test whose claim is about "the device" has to know
    /// when that fallback moved the run, so it can scope the claim to the device the run started on.
    static const std::string &GetFirstDeviceName() { return s_firstDeviceName; }

    /// @return The graph's resource allocator, valid for the lifetime of this fixture.
    RenderGraph::IGraphResourceAllocator *GetGraphAllocator() const { return m_graphAllocator.get(); }

private:
    /// Runs the construction steps. Called from the constructor, so a throw can be caught and cleaned up.
    void Initialize(ConstructionFailure failure)
    {
        // Muyo #324 removed the process-wide device and allocator; the fixture owns both and publishes
        // them through the renderer's handles for the resource managers and test helpers that use them.
        SetRendererDevice(&m_device);
        SetRendererMemoryAllocator(&m_memoryAllocator);
        // The test host creates a headless surface when the loader offers one, so the device is given a
        // real present queue and the frame-sync/present path is exercisable in CI. Where the extension
        // is absent the surface stays null and the device is created exactly as before.
        const bool bHeadlessSurface = HasInstanceExtension(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME) &&
                                      HasInstanceExtension(VK_KHR_SURFACE_EXTENSION_NAME);
        std::vector<const char *> instanceExtensions;
        if (bHeadlessSurface)
        {
            instanceExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
            instanceExtensions.push_back(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME);
        }
        // The test host opts in to validation here, explicitly: the device no longer appends the layer
        // or creates a messenger on its own (#58). Keeping the opt-in is what preserves the suite's
        // contract that a validation ERROR fails the run (AGENTS.md section 4), and it is the same
        // helper the apps use.
        InitializeDeviceWithValidation(&m_device, instanceExtensions);
        // Record the device the run started on before any later fixture can see the #157 fallback move it.
        if (s_firstDeviceName.empty()) s_firstDeviceName = m_device.GetPhysicalDeviceName();
#ifdef FEATURE_RAY_TRACING
        // Device-level ray tracing entry points are resolved through the instance.
        VkExt::LoadInstanceFunctions(m_device.GetInstance());
#endif
        if (bHeadlessSurface)
        {
            const auto pfnCreateHeadlessSurface = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
                vkGetInstanceProcAddr(m_device.GetInstance(), "vkCreateHeadlessSurfaceEXT"));
            if (pfnCreateHeadlessSurface != nullptr)
            {
                VkHeadlessSurfaceCreateInfoEXT surfaceInfo{VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
                pfnCreateHeadlessSurface(m_device.GetInstance(), &surfaceInfo, nullptr, &m_surface);
            }
        }

        // Request the optional mesh tier only from the mesh fixture, and the heap extension chain only when
        // the selected device reports both extensions and both features. A test host that requested them
        // unconditionally would turn an unsupported CI device into a red build before the case could skip;
        // the [test device] line says what this run exercised.
        std::vector<const char *> deviceExtensions = GetTestDeviceExtensions();
        std::vector<void *> deviceFeatures = GetTestDeviceFeatures();
        if (m_bRequestMeshShader && DeviceSupportsMeshShader())
        {
            if (std::find(deviceExtensions.begin(), deviceExtensions.end(), VK_EXT_MESH_SHADER_EXTENSION_NAME) ==
                deviceExtensions.end())
            {
                deviceExtensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);
            }
            m_meshShaderFeatures =
                VkPhysicalDeviceMeshShaderFeaturesEXT{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
            m_meshShaderFeatures.meshShader = VK_TRUE;
            deviceFeatures.push_back(&m_meshShaderFeatures);
        }
        if (DeviceSupportsDescriptorHeap())
        {
            deviceExtensions.push_back(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME);
            deviceExtensions.push_back(VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME);
        }
        if (m_surface != VK_NULL_HANDLE) deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (failure == ConstructionFailure::DeviceCreation)
        {
            // A name no loader registers, so the throw comes from `CreateDevice`'s real unsupported-
            // extension check rather than from a fake throw in the fixture (#278).
            deviceExtensions.push_back("VK_EXT_muyo_test_forced_device_creation_failure");
        }
        const VkSurfaceKHR *pSurface = m_surface != VK_NULL_HANDLE ? &m_surface : nullptr;
        m_device.CreateDevice(deviceExtensions, std::vector<const char *>(), pSurface, deviceFeatures);
        if (failure == ConstructionFailure::AfterDeviceCreation)
        {
            // The partial state this seam forces: a logical device exists, but no command pools, allocator
            // or managers were created from it. Cleanup has to destroy the device, not leave it live.
            throw std::runtime_error("GraphicsTestEnv: forced failure after device creation (test seam)");
        }
        // The loader can offer the extension while the chosen device does not support the surface (AMDVLK
        // does not, Lavapipe does). `CreateDevice` then selects no present family; drop the surface so
        // present-path tests report their scope instead of using an unsupported one.
        if (m_surface != VK_NULL_HANDLE && m_device.GetPresentQueue() == VK_NULL_HANDLE)
        {
            vkDestroySurfaceKHR(m_device.GetInstance(), m_surface, nullptr);
            m_surface = VK_NULL_HANDLE;
        }

        // Say which device this run is on, once. A "tests passed" line does not distinguish a
        // driver from a software rasteriser, and this suite has silently run on both for the same
        // commit; verification tables record the device name for that reason (AGENTS.md section 4).
        // The topology note matters too: a device with a single queue family exercises none of the
        // cross-queue code, so a green run there is not evidence about it. Driver, Mesa/loader and the
        // heap/untyped feature bits are recorded beside it because B0 is a go/no-go and an unsupported
        // row has to be visible in the run that did not exercise it.
        static bool bLoggedDevice = false;
        if (!bLoggedDevice)
        {
            bLoggedDevice = true;
            VkPhysicalDeviceProperties deviceProperties{};
            vkGetPhysicalDeviceProperties(m_device.GetPhysicalDevice(), &deviceProperties);
            VkPhysicalDeviceDriverProperties driverProperties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
            VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            properties2.pNext = &driverProperties;
            vkGetPhysicalDeviceProperties2(m_device.GetPhysicalDevice(), &properties2);

            VkRenderDevice *pDevice = &m_device;
            const VkPhysicalDeviceDescriptorHeapPropertiesEXT &heapProperties = pDevice->GetDescriptorHeapProperties();
            std::cerr
                << "[test device] " << deviceProperties.deviceName << " (Vulkan "
                << VK_VERSION_MAJOR(deviceProperties.apiVersion) << "." << VK_VERSION_MINOR(deviceProperties.apiVersion)
                << "." << VK_VERSION_PATCH(deviceProperties.apiVersion) << ", driver=" << driverProperties.driverName
                << " " << driverProperties.driverInfo << ", loader=" << VK_VERSION_MAJOR(pDevice->GetInstanceVersion())
                << "." << VK_VERSION_MINOR(pDevice->GetInstanceVersion()) << "."
                << VK_VERSION_PATCH(pDevice->GetInstanceVersion())
                << ") - heap: descriptorHeap=" << (pDevice->IsDescriptorHeapSupported() ? "true" : "false") << " ("
                << (pDevice->IsDescriptorHeapEnabled()
                        ? "enabled"
                        : (pDevice->IsDescriptorHeapSupported() ? "available, not requested" : "unsupported"))
                << ")" << ", shaderUntypedPointers=" << (pDevice->IsShaderUntypedPointersSupported() ? "true" : "false")
                << " ("
                << (pDevice->IsShaderUntypedPointersEnabled()
                        ? "enabled"
                        : (pDevice->IsShaderUntypedPointersSupported() ? "available, not requested" : "unsupported"))
                << ")" << ", sizes sampler/image/buffer/AS=" << pDevice->GetDescriptorSize(VK_DESCRIPTOR_TYPE_SAMPLER)
                << "/" << pDevice->GetDescriptorSize(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) << "/"
                << pDevice->GetDescriptorSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) << "/"
                << pDevice->GetDescriptorSize(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
                << ", mesh: meshShader=" << (pDevice->IsMeshShaderSupported() ? "supported" : "unsupported")
                << (pDevice->IsMeshShaderEnabled() ? " (enabled)" : " (not enabled)")
                << ", taskShader=" << (pDevice->IsTaskShaderSupported() ? "supported" : "unsupported")
                << (pDevice->IsTaskShaderEnabled() ? " (enabled)" : " (not enabled)")
                << ", maxPushData=" << heapProperties.maxPushDataSize << " - "
                << (pDevice->IsComputeQueueDedicated() ? "dedicated compute family present, cross-queue path exercised"
                                                       : "single queue family, cross-queue path NOT exercised")
                << std::endl;
        }
        m_device.CreateCommandPools();
        m_bCommandPoolsCreated = true;
        m_memoryAllocator.Initalize(&m_device);
        m_bMemoryAllocatorInitialized = true;
        // The graph's VMA-backed allocator, the device-side implementation of the graph-owned resource
        // interface (#272), built from the device and allocator this fixture owns (#324). One per fixture:
        // builders own their resources and release them through it.
        m_graphAllocator = std::make_unique<VkGraphResourceAllocator>(m_device, m_memoryAllocator);
        SetRendererGraphAllocator(m_graphAllocator.get());
        GetRenderResourceManager()->Initialize();
        GetSamplerManager()->createSamplers();
        m_bSamplersCreated = true;
    }
    /// Tears down everything this fixture created, child before parent.
    ///
    /// Called by the destructor and by the constructor's `catch`, so it runs against partial construction:
    /// no instance yet, an instance without a device, a device without pools or managers. The flags record
    /// the steps whose teardown must not run before the step itself completed; the remaining teardown calls
    /// are documented no-ops when their subject is absent. Every step resets its flag, so a second call is
    /// not a double destroy.
    void Destroy()
    {
        if (m_bSamplersCreated)
        {
            GetSamplerManager()->destroySamplers();
            m_bSamplersCreated = false;
        }
        GetTextureResourceManager()->Destroy();
        GetRenderResourceManager()->Unintialize();
        if (m_bCommandPoolsCreated)
        {
            m_device.DestroyCommandPools();
            m_bCommandPoolsCreated = false;
        }
        // The graph allocator holds no Vulkan objects of its own, but reset it while the memory allocator
        // it refers to is still alive, and before the fixture's own teardown releases that allocator.
        SetRendererGraphAllocator(nullptr);
        m_graphAllocator.reset();
        if (m_bMemoryAllocatorInitialized)
        {
            m_memoryAllocator.Unintialize();
            m_bMemoryAllocatorInitialized = false;
        }
        m_device.DestroyDevice();
        if (m_surface != VK_NULL_HANDLE)
        {
            vkDestroySurfaceKHR(m_device.GetInstance(), m_surface, nullptr);
            m_surface = VK_NULL_HANDLE;
        }
        m_device.Unintialize();
        SetRendererMemoryAllocator(nullptr);
        SetRendererDevice(nullptr);
    }

protected:
    DrawLists m_mDrawList;

private:
    /// The device this fixture owns and publishes while it is alive (Muyo #324).
    VkRenderDevice m_device;
    /// The memory allocator this fixture owns and publishes while it is alive.
    VkMemoryAllocator m_memoryAllocator;
    /// Device-side implementation of the graph's resource/allocator interface (#272).
    std::unique_ptr<RenderGraph::IGraphResourceAllocator> m_graphAllocator;
    /// Does the loader offer this instance extension? Asked before `vkCreateInstance`, because enabling
    /// an absent one fails instance creation for every test rather than only the surface ones.
    static bool HasInstanceExtension(const char *name)
    {
        uint32_t count = 0;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS) return false;
        std::vector<VkExtensionProperties> props(count);
        if (vkEnumerateInstanceExtensionProperties(nullptr, &count, props.data()) != VK_SUCCESS) return false;
        for (const VkExtensionProperties &prop : props)
        {
            if (std::strcmp(prop.extensionName, name) == 0) return true;
        }
        return false;
    }

    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    bool m_bRequestMeshShader = false;
    VkPhysicalDeviceMeshShaderFeaturesEXT m_meshShaderFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};

    // Construction steps whose teardown must not run before the step completed. Each flag is set only after
    // its step returns; a step that fails part-way fails through `VK_ASSERT`, which aborts the process, so
    // there is no half-created state for teardown to leave behind.
    bool m_bCommandPoolsCreated = false;
    bool m_bMemoryAllocatorInitialized = false;
    bool m_bSamplersCreated = false;

    /// The step `FailNextConstructionForTest` armed; consumed by the next constructor. Test-only.
    static inline ConstructionFailure s_nextConstructionFailure = ConstructionFailure::None;

    /// The physical device the first environment in this process selected; see `GetFirstDeviceName`.
    static inline std::string s_firstDeviceName;

    /// @return True when the selected device exposes both heap extensions and reports both features.
    ///
    /// Checked before requesting the chain so an unsupported device keeps its existing tests; the heap
    /// probe itself skips with the same condition. The two features are queried rather than inferred from
    /// the extension strings: a device can expose an extension and report the feature false.
    bool DeviceSupportsDescriptorHeap()
    {
        VkPhysicalDevice physicalDevice = m_device.GetPhysicalDevice();
        uint32_t nExtensionCount = 0;
        if (vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &nExtensionCount, nullptr) != VK_SUCCESS)
        {
            return false;
        }
        std::vector<VkExtensionProperties> extensions(nExtensionCount);
        if (vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &nExtensionCount, extensions.data()) !=
            VK_SUCCESS)
        {
            return false;
        }
        const auto hasExtension = [&extensions](const char *name)
        {
            for (const VkExtensionProperties &extension : extensions)
            {
                if (std::strcmp(extension.extensionName, name) == 0) return true;
            }
            return false;
        };
        if (!hasExtension(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME) ||
            !hasExtension(VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME))
        {
            return false;
        }

        VkPhysicalDeviceDescriptorHeapFeaturesEXT heapFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 heapQuery{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        heapQuery.pNext = &heapFeatures;
        vkGetPhysicalDeviceFeatures2(physicalDevice, &heapQuery);

        VkPhysicalDeviceShaderUntypedPointersFeaturesKHR untypedFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_UNTYPED_POINTERS_FEATURES_KHR};
        VkPhysicalDeviceFeatures2 untypedQuery{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        untypedQuery.pNext = &untypedFeatures;
        vkGetPhysicalDeviceFeatures2(physicalDevice, &untypedQuery);

        return heapFeatures.descriptorHeap == VK_TRUE && untypedFeatures.shaderUntypedPointers == VK_TRUE;
    }

    /// @return True when the selected device exposes VK_EXT_mesh_shader and reports the meshShader feature.
    ///
    /// Queried before the extension is requested, so the mesh fixture can skip on a device without the
    /// tier instead of failing device creation for the whole suite.
    bool DeviceSupportsMeshShader()
    {
        VkPhysicalDevice physicalDevice = m_device.GetPhysicalDevice();
        uint32_t nExtensionCount = 0;
        if (vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &nExtensionCount, nullptr) != VK_SUCCESS)
        {
            return false;
        }
        std::vector<VkExtensionProperties> extensions(nExtensionCount);
        if (vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &nExtensionCount, extensions.data()) !=
            VK_SUCCESS)
        {
            return false;
        }
        bool bHasExtension = false;
        for (const VkExtensionProperties &extension : extensions)
        {
            if (std::strcmp(extension.extensionName, VK_EXT_MESH_SHADER_EXTENSION_NAME) == 0)
            {
                bHasExtension = true;
                break;
            }
        }
        if (!bHasExtension) return false;

        VkPhysicalDeviceMeshShaderFeaturesEXT meshFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        query.pNext = &meshFeatures;
        vkGetPhysicalDeviceFeatures2(physicalDevice, &query);
        return meshFeatures.meshShader == VK_TRUE;
    }

    // Device extensions required by the tests. Ray tracing must be requested here so the
    // acceleration-structure / SBT pools created by the memory allocator are valid.
    static const std::vector<const char *> &GetTestDeviceExtensions()
    {
        static const std::vector<const char *> extensions = {
#ifdef FEATURE_RAY_TRACING
            VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
            VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
#endif
        };
        return extensions;
    }

    static const std::vector<void *> &GetTestDeviceFeatures()
    {
        static std::vector<void *> features = []
        {
            std::vector<void *> f;
#ifdef FEATURE_RAY_TRACING
            static VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtFeature = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
            static VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeature = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
            rtFeature.rayTracingPipeline = VK_TRUE;
            asFeature.accelerationStructure = VK_TRUE;
            f.push_back(&asFeature);
            f.push_back(&rtFeature);
#endif
            return f;
        }();
        return features;
    }
};

/// Test fixture whose device requests VK_EXT_mesh_shader (meshShader only; taskShader stays off), so
/// mesh-pipeline cases run without changing the default fixture's stage set.
class GraphicsMeshTestEnv : public GraphicsTestEnv
{
public:
    GraphicsMeshTestEnv() : GraphicsTestEnv(/*bRequestMeshShader=*/true) {}
};

class GraphicsTestEnvMazdaScene : public GraphicsTestEnv
{
public:
    GraphicsTestEnvMazdaScene()
    {
        // SceneManager / MeshResourceManager / PerObjResourceManager are process-wide caches, while
        // the device (and therefore every GPU resource) is recreated for each test case. Load the
        // scene once and re-upload the shared buffers against the new device.
        if (GetSceneManager()->GetAllScenes().empty())
        {
            GetSceneManager()->LoadSceneFromFile("assets/mazda_mx-5_spot/untitled.gltf");
        }
        // GatherDrawLists populates the per-object data on first use.
        m_mDrawList = GetSceneManager()->GatherDrawLists();
        GetMeshResourceManager()->UploadMeshData();
        GetPerObjResourceManager()->Upload();
        GetMaterialManager()->RefreshGPUResources();
    }
};

/// The graph services for the fixture this process has published.
///
/// The device and the graph allocator are owned by `GraphicsTestEnv` (Muyo #324 removed the library's
/// convenience constructor); a test that builds a graph without a custom allocator or heap names the
/// same two services here instead of repeating the initializer.
/// @return Services naming the fixture's device and graph resource allocator.
inline RenderGraph::RenderGraphServices GetRendererGraphServices()
{
    return RenderGraph::RenderGraphServices{.device = GetRendererDevice(),
                                            .resourceAllocator = GetRendererGraphAllocator()};
}
}  // namespace Muyo
