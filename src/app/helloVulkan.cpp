#include <vulkan/vulkan_core.h>

#include <stdexcept>
#define GLFW_INCLUDE_VULKAN
#define GLM_FORCE_DEPTH_ZERO_TO_ONE

#include <GLFW/glfw3.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "Camera.h"
#include "Debug.h"
#include "Debug/DebugUIOverlay.h"
#include "Debug/RenderGraphTracePage.h"
#include "Debug/Validation.h"
#include "DescriptorHeapService.h"
#include "EventSystem.h"
#include "FrameSync.h"
#include "Geometry.h"
#include "ImGuiControl.h"
#include "Material.h"
#include "Passes/UIPass.h"
#include "RenderGraph/RenderGraphBuilder.h"
#include "RenderPipeline.h"
#include "RenderResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "SceneManager.h"
#include "Swapchain.h"
#include "Texture.h"
#include "VkExtFuncsLoader.h"
#include "VkGraphResourceAllocator.h"
#include "VkMemoryAllocator.h"
#include "VkRenderDevice.h"

#if defined(USE_SDL)
#include "WindowSDL.h"
#else
#include "WindowGLFW.h"
#endif

using namespace Muyo;
using namespace Muyo::RenderGraph;

bool g_bWaylandExt = false;
const int WIDTH = 1920;
const int HEIGHT = 1080;

// The graph and FrameSync both support more than one execution, but this app still uses one slot. Raising
// it is a separate change: the UI vertex/index pair is per swapchain image, and the heap's rings are
// configured from this constant.
constexpr uint32_t kImagesInFlight = 1;
// Same format and mode the legacy manager used, so the port does not change what the surface presents.
constexpr VkSurfaceFormatKHR kSwapchainFormat = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
constexpr VkPresentModeKHR kPresentMode = VK_PRESENT_MODE_FIFO_KHR;

static int s_framebufferWidth = WIDTH;
static int s_framebufferHeight = HEIGHT;
// The app owns the camera now that the legacy renderer is gone. The event callbacks are registered before
// the camera exists and only run after the frame loop starts, so a guarded pointer is enough.
static Arcball *s_pArcball = nullptr;

/// Load (or reload) the environment-map preview texture. IBL used to own this; the graph's UI node
/// imports the texture by name each frame, so reloading is just replace-and-let-the-next-import-see-it.
/// The caller is the frame loop after BeginFrame, i.e. with the previous execution already waited, so
/// destroying the old texture cannot strand in-flight GPU work.
static TextureResource *LoadEnvironmentMap(const std::string &path)
{
    GetRenderResourceManager()->RemoveResource("EnvMap");
    return GetRenderResourceManager()->GetTexture("EnvMap", path);
}

///
// Arcball callbacks
static void clickArcballCallback(int button, int action)
{
    if (Arcball *pArcball = s_pArcball)
    {
        // Left orbits, middle pans (the Unity-like mapping); either release ends the drag, so a drag that
        // changes buttons mid-way stops rather than continuing in the other mode.
        Arcball::DragMode mode = Arcball::DragMode::NONE;
        if (button == Input::Button::BUTTON_LEFT)
        {
            mode = Arcball::DragMode::ORBIT;
        }
        else if (button == Input::Button::BUTTON_MIDDLE)
        {
            mode = Arcball::DragMode::PAN;
        }
        if (mode == Arcball::DragMode::NONE)
        {
            return;
        }
        if (EventState::PRESSED == action)
        {
            pArcball->StartDragging(mode);
        }
        else if (EventState::RELEASED == action)
        {
            pArcball->StopDragging();
        }
    }
}

static void rotateArcballCallback(double xpos, double ypos)
{
    if (Arcball *pArcball = s_pArcball)
    {
        pArcball->UpdateDrag(glm::vec2(xpos, ypos));
    }
}

///////////////////////////////////////////////////////////////////////////////
// event callbacks
///////////////////////////////////////////////////////////////////////////////

static void InitEventHandlers()
{
    auto pMove = EventSystem::sys()->globalEvent<EventType::MOUSEMOTION, GlobalMotionEvent>();
    pMove->Watch([](uint32_t, float sx, float sy) { rotateArcballCallback(sx, sy); });

    auto pBtn = EventSystem::sys()->globalEvent<EventType::MOUSEBUTTON, GlobalButtonEvent>();
    pBtn->Watch([](uint32_t, Input::Button btn, EventState state) { clickArcballCallback(btn, state); });

    auto pWheel = EventSystem::sys()->globalEvent<EventType::MOUSEWHEEL, GlobalWheelEvent>();

    pWheel->Watch(
        [](uint32_t, double, double yoffset)
        {
            if (Arcball *pArcball = s_pArcball)
            {
                pArcball->AddZoom(yoffset * -0.1f);
            }
        });

    auto pResize = EventSystem::sys()->globalEvent<EventType::WINDOWRESIZE, GlobalResizeEvent>();
}

///////////////////////////////////////////

std::vector<const char *> GetRequiredInstanceExtensions()
{
    std::vector<const char *> vExtensions;
    std::string error;

    if (Window::GetVulkanInstanceExtensions(vExtensions, error) != Window::VulkanInstanceExtensionStatus::Success)
        throw std::runtime_error("helloVulkan: " + error);
    // const char *waylandExt = "VK_KHR_wayland_surface";
    // query if we have wayland surface, nvidia GPU will not work with it
    // bool waylandSurface = std::find_if(std::begin(vExtensions),
    //                               std::end(vExtensions),
    //                               [waylandExt](const char *ext) {
    //                                   return std::strcmp(ext, waylandExt) == 0;
    //                               }) != std::end(vExtensions);

    // This exteinsion is required by logical device's multiview extension
    vExtensions.push_back("VK_KHR_get_physical_device_properties2");
    return vExtensions;
}

std::vector<const char *> GetRequiredDeviceExtensions()
{
    std::vector<const char *> vDeviceExtensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_KHR_SPIRV_1_4_EXTENSION_NAME,

        VK_KHR_MULTIVIEW_EXTENSION_NAME,
        VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,

        // The graph path is descriptor-heap-only (B1b). Requesting both extensions here makes a device
        // without them fail at creation with the missing extension named, rather than at the first graph
        // node's Build(). CreateDevice appends and verifies the matching feature structs.
        VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME,
        VK_KHR_SHADER_UNTYPED_POINTERS_EXTENSION_NAME,

#ifdef FEATURE_RAY_TRACING
        // Ray tracing extensions
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
    // VK_EXT_descriptor_indexing is core in Vulkan 1.2. Enabling the extension while
    // chaining VkPhysicalDeviceVulkan12Features requires descriptorIndexing = VK_TRUE
    // (VUID-VkDeviceCreateInfo-ppEnabledExtensionNames-02833), so rely on the core feature instead.
#endif
    };
    return vDeviceExtensions;
}

void cleanup()
{
    GetRendererDevice()->DestroyCommandPools();
    GetRenderResourceManager()->Unintialize();
    GetRendererMemoryAllocator()->Unintialize();
    GetRendererDevice()->DestroyDevice();
    GetRendererDevice()->Unintialize();
    Window::Uninitialize();
}

int main(int argc, char **argv)
{
    // Before the window, the device and the swapchain: a missing argument is not worth ten seconds of
    // Vulkan start-up, and the usage text reads better as the first thing the process says.
    if (argc != 2)
    {
        std::cerr << "usage: " << argv[0] << " <scene.gltf>" << std::endl
                  << "  e.g. " << argv[0] << " assets/mazda_mx-5_spot/untitled.gltf" << std::endl
                  << "  Paths are relative to the working directory; the .gltf's own buffers and" << std::endl
                  << "  textures are resolved relative to the .gltf." << std::endl;
        return 1;
    }
    // Muyo #324 removed the process-wide device and allocator: this host owns both and publishes them
    // through the renderer's handles for the source, swapchain and resource managers that consume them.
    VkRenderDevice device;
    VkMemoryAllocator memoryAllocator;
    SetRendererDevice(&device);
    SetRendererMemoryAllocator(&memoryAllocator);
    // Load mesh into memory
    if (!Window::Initialize("hello Vulkan", WIDTH, HEIGHT)) return -1;

    // Create Instace
    std::vector<const char *> vInstanceExtensions = GetRequiredInstanceExtensions();
    // Host policy: this app opts in to validation and the debug messenger (#58). The device itself
    // appends neither layer nor extension.
    InitializeDeviceWithValidation(&device, vInstanceExtensions);
    VkExt::LoadInstanceFunctions(device.GetInstance());

    // Create swapchain
    VkSurfaceKHR surface = Window::GetVulkanSurface(device.GetInstance());

    // Create device
    // Included in features12
    // VkPhysicalDeviceBufferDeviceAddressFeatures bufferDeviceAddressFeatrues = {};
    // bufferDeviceAddressFeatrues.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;
    // bufferDeviceAddressFeatrues.bufferDeviceAddress = VK_TRUE;

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rayTracingFeature = {};
    rayTracingFeature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
    rayTracingFeature.rayTracingPipeline = VK_TRUE;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR accStructFeature = {};
    accStructFeature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    accStructFeature.accelerationStructure = VK_TRUE;

    std::vector<void *> features;
    // features.push_back(&bufferDeviceAddressFeatrues);
    if (device.IsRayTracingSupported())
    {
        features.push_back(&rayTracingFeature);
        features.push_back(&accStructFeature);
    }

    device.CreateDevice(GetRequiredDeviceExtensions(),  // Extensions
                        std::vector<const char *>(),    // Layers
                        &surface, features);

    memoryAllocator.Initalize(&device);

    device.CreateCommandPools();

    // Initialize managers
    GetSamplerManager()->createSamplers();

    InitEventHandlers();

    {
        // The scene is the only input this app has, and it used to be a hardcoded path with a dozen
        // commented-out alternatives beside it, which made every scene change a source edit. It is an
        // argument now (validated at the top of main), and the importer resolves the glTF's buffers and
        // textures relative to the file.
        // Passed through verbatim: the old code loaded `path.relative_path()`, which strips the root, so
        // an absolute path passed its existence check and then loaded a relative spelling of itself.
        GetSceneManager()->LoadSceneFromFile(argv[1]);

        // Finalize material buffer
        GetMaterialManager()->CreateDefaultMaterial();
        GetMaterialManager()->UploadMaterialBuffer();

        // update framebuffer size
        Window::GetFramebufferSize(s_framebufferWidth, s_framebufferHeight);

        // The app owns the camera now (#51), and it frames the scene it was given instead of assuming a
        // scale: a hardcoded eye 2 units from the origin framed a ~4-unit car acceptably and put a
        // 0.7-unit chess set edge-on, so every new scene needed a camera edit in this file too.
        const float kFovY = glm::radians(80.0f);  // unchanged from the fixed camera this replaces
        const std::optional<AABB> sceneBounds = GetSceneManager()->GetWorldAABB();
        // A scene with no geometry has nothing to frame; a unit box keeps the projection sane rather than
        // dividing by a zero radius.
        const glm::vec3 boundsMin = sceneBounds ? sceneBounds->vMin : glm::vec3(-1.0F);
        const glm::vec3 boundsMax = sceneBounds ? sceneBounds->vMax : glm::vec3(1.0F);
        const float aspect = static_cast<float>(s_framebufferWidth) / static_cast<float>(s_framebufferHeight);
        const FramedView framed = FrameBounds(boundsMin, boundsMax, kFovY, aspect);
        auto pSceneCamera =
            std::make_unique<Arcball>(glm::perspective(kFovY, aspect, framed.fNear, framed.fFar),
                                      glm::lookAt(framed.eye,                    // Eye
                                                  framed.center,                 // Center
                                                  glm::vec3(0.0f, 1.0f, 0.0f)),  // Up
                                      framed.fNear,                              // near
                                      framed.fFar,                               // far
                                      static_cast<float>(s_framebufferWidth), static_cast<float>(s_framebufferHeight));
        s_pArcball = pSceneCamera.get();

        // IBL used to load this as a side effect; the UI preview imports it by name, so the app loads it.
        if (LoadEnvironmentMap("assets/hdr/black.hdr") == nullptr)
        {
            throw std::runtime_error("helloVulkan: the environment-map preview texture was not created.");
        }

        DrawLists dl = GetSceneManager()->GatherDrawLists();
        GetSceneManager()->ConstructLightBufferFromDrawLists(dl);

        // ── The graph owns the frame loop and the present from here (#20 increment 1) ────────────────
        {
            int initialWidth = 0;
            int initialHeight = 0;
            Window::GetFramebufferSize(initialWidth, initialHeight);
            Swapchain swapchain;
            // The window owns the surface, so the swapchain must not destroy it; the app destroys it below.
            swapchain.CreateSwapchain(
                surface, kSwapchainFormat, kPresentMode, kImagesInFlight, /*bOwnSurface=*/false,
                VkExtent2D{static_cast<uint32_t>(initialWidth), static_cast<uint32_t>(initialHeight)});
            FrameSync frameSync(&device, &swapchain, kImagesInFlight);

            // The debug UI is host-side: the overlay owns the ImGui context, the pages and the font
            // texture; the UI graph node composites its draw data.
            DebugUIOverlay overlay;
            overlay.RegisterPage<DockSpace>("DockSpace");
            overlay.RegisterPage<ResourceManagerDebugPage>("Render Manager Resources");
            overlay.RegisterPage<SceneDebugPage>("Loaded Scenes");
            overlay.RegisterPage<EnvironmentMapDebugPage>("Env HDRs");
            overlay.RegisterPage<LightsDebugPage>("Lights");
            overlay.RegisterPage<CameraDebugPage>("MainCamera");
            // The render-graph trace page was the one thing helloVulkanRG had that this app did not: the
            // lane view of recorded executions. It is an IDebugUIPage, so the overlay hosts it and renders
            // it in registration order like the other pages; the pipeline's trace sink below fills it.
            auto *pTracePage = overlay.RegisterPage<RenderGraphTracePage>("Render graph execution");

            // One vertex/index pair per swapchain image: with a frame in flight, frame N+1 must not
            // overwrite the UI data frame N's GPU work is still reading.
            const std::vector<ImDrawVert> dummyVertices = {ImDrawVert{{0.0F, 0.0F}, {0.0F, 0.0F}, 0}};
            const std::vector<ImDrawIdx> dummyIndices = {0};
            std::vector<VertexBuffer<ImDrawVert> *> pUIVertices;
            std::vector<IndexBuffer *> pUIIndices;
            const auto ensureUIBuffers = [&]()
            {
                const uint32_t imageCount = swapchain.GetImageCount();
                pUIVertices.resize(imageCount, nullptr);
                pUIIndices.resize(imageCount, nullptr);
                for (uint32_t i = 0; i < imageCount; ++i)
                {
                    if (pUIVertices[i] == nullptr)
                    {
                        pUIVertices[i] = GetRenderResourceManager()->GetVertexBuffer<ImDrawVert>(
                            "UIVertexBuffer" + std::to_string(i), dummyVertices, false);
                    }
                    if (pUIIndices[i] == nullptr)
                    {
                        pUIIndices[i] = GetRenderResourceManager()->GetIndexBuffer("UIIndexBuffer" + std::to_string(i),
                                                                                   dummyIndices, false);
                    }
                }
            };
            ensureUIBuffers();

            // The builder's slots and the heap's per-execution rings must agree, so configure the heap from
            // the same constant.
            // The GBUFFER node gives every material texture one *static* sampled-image descriptor, so the
            // image region must hold the scene's textures as well as the default 256 slots. Sizing it from
            // the scene keeps a texture-heavy scene from exhausting the region where the legacy descriptor
            // array had no such limit.
            const auto &sceneTextures = GetTextureResourceManager()->GetTextures();
            const uint32_t imageSlots = std::max(256u, static_cast<uint32_t>(sceneTextures.size()) + 16u);
            DescriptorHeapService heap;
            heap.Initialize(&device,
                            DescriptorHeapService::Config{.imageSlots = imageSlots, .inFlightCount = kImagesInFlight});
            // Match the legacy UI's SAMPLER_1_MIPS: linear filtering, clamp, one mip. The FINAL node uses
            // the same state for the composite.
            VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            samplerInfo.magFilter = VK_FILTER_LINEAR;
            samplerInfo.minFilter = VK_FILTER_LINEAR;
            samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.maxLod = 1.0F;
            const DescriptorSlot uiSamplerSlot = heap.AcquireSampler(samplerInfo);
            // Material UVs are glTF data and may lie outside [0,1] (the Mazda tyre uses V 1..2); the
            // UI's clamp sampler turns those into the texture edge. Keep clamp for UI/FINAL, repeat for
            // the GBUFFER's material textures.
            VkSamplerCreateInfo materialSamplerInfo = samplerInfo;
            materialSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            materialSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            materialSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            const DescriptorSlot materialSamplerSlot = heap.AcquireSampler(materialSamplerInfo);

            // One pipeline for the process: it assembles the passes (Passes/*.cpp) into a single graph,
            // and Build() is per frame - the resource/pipeline/descriptor caches make an unchanged
            // declaration cheap. Only the acquired swapchain image changes per frame.
            VkGraphResourceAllocator graphAllocator(device, memoryAllocator);
            RenderPipeline pipeline(
                RenderGraphServices{.device = &device, .resourceAllocator = &graphAllocator, .descriptorHeap = &heap},
                RenderPipelineCreateInfo{.sceneExtent = VkExtent2D{static_cast<uint32_t>(s_framebufferWidth),
                                                                   static_cast<uint32_t>(s_framebufferHeight)},
                                         .inFlightCount = kImagesInFlight,
                                         .pCamera = s_pArcball,
                                         .pOverlay = &overlay,
                                         .uiSampler = uiSamplerSlot,
                                         .materialSampler = materialSamplerSlot,
                                         .pSwapchain = &swapchain,
                                         .pUIVertices = pUIVertices[0],
                                         .pUIIndices = pUIIndices[0],
                                         .pDrawLists = &dl});
            // Record every execution for the trace page. The sink's presence is what turns tracing on,
            // and it costs one null check per node when the page is not shown.
            pipeline.SetTraceSink([page = pTracePage](RenderGraph::RenderGraphTrace trace)
                                  { page->Push(std::move(trace)); });

            // Drain, recreate the swapchain at the window's new size, and rebuild the graph's per-execution
            // device objects. The graph's scene targets stay at their creation extent (the manager's
            // viewport); FINAL stretches the composite into the new swapchain, and muyo-renderer#14 owns
            // the camera aspect.
            const auto recreateSwapchain = [&]()
            {
                VK_ASSERT(vkDeviceWaitIdle(GetRendererDevice()->GetDevice()));
                const VkSurfaceKHR reclaimed = swapchain.GetSurface();
                swapchain.DestroySwapchain();
                int width = 0;
                int height = 0;
                Window::GetFramebufferSize(width, height);
                swapchain.CreateSwapchain(reclaimed, kSwapchainFormat, kPresentMode, kImagesInFlight,
                                          /*bOwnSurface=*/false,
                                          VkExtent2D{static_cast<uint32_t>(width), static_cast<uint32_t>(height)});
                frameSync.OnSwapchainRecreated();
                ensureUIBuffers();
                pipeline.ReleaseCachedDeviceObjects();
            };

            while (!Window::ShouldQuit())
            {
                Window::ProcessEvents();

                int framebufferWidth = 0;
                int framebufferHeight = 0;
                Window::GetFramebufferSize(framebufferWidth, framebufferHeight);
                if (framebufferWidth > 0 && framebufferHeight > 0 &&
                    (static_cast<uint32_t>(framebufferWidth) != swapchain.GetSwapchainExtent().width ||
                     static_cast<uint32_t>(framebufferHeight) != swapchain.GetSwapchainExtent().height))
                {
                    recreateSwapchain();
                }

                // BeginFrame waits the slot's previous execution, which is what makes rebuilding and
                // re-uploading the UI draw data safe with one slot in flight.
                const std::optional<FrameSync::Frame> frame = frameSync.BeginFrame();
                if (!frame.has_value())
                {
                    // Out of date (a resize).
                    recreateSwapchain();
                    continue;
                }

                // The graph owns the whole frame now. The overlay builds the debug UI's draw data, and
                // the graph's UI node composites it over the lighting output.
                DebugUIFrame uiFrame;
                uiFrame.width = static_cast<uint32_t>(s_framebufferWidth);
                uiFrame.height = static_cast<uint32_t>(s_framebufferHeight);
                uiFrame.camera = s_pArcball;
                uiFrame.reloadEnvironmentMap = [](const std::string &path)
                {
                    if (LoadEnvironmentMap(path) == nullptr)
                    {
                        throw std::runtime_error("helloVulkan: the environment-map preview texture was not recreated.");
                    }
                };
                uiFrame.textureId = [](const std::string &name) -> ImTextureID
                { return name == "EnvMap" ? kEnvMapTextureId : kFontTextureId; };
                overlay.BuildFrame(uiFrame);

                // The environment page can reload the map during BuildFrame, so resolve the current texture
                // after it and re-import it for this execution.
                TextureResource *pFrameEnvMap = GetRenderResourceManager()->GetResource<TextureResource>("EnvMap");
                if (pFrameEnvMap == nullptr)
                {
                    throw std::runtime_error("helloVulkan: the environment map disappeared during the UI frame.");
                }
                ImDrawData *pDrawData = overlay.GetDrawData();
                VertexBuffer<ImDrawVert> *pFrameVertices = pUIVertices[frame->imageIndex];
                IndexBuffer *pFrameIndices = pUIIndices[frame->imageIndex];
                if (pDrawData != nullptr && pDrawData->TotalVtxCount > 0)
                {
                    pFrameVertices->SetData(nullptr, pDrawData->TotalVtxCount * sizeof(ImDrawVert));
                    pFrameIndices->SetData(nullptr, pDrawData->TotalIdxCount * sizeof(ImDrawIdx));
                    auto *pVertexDst = static_cast<ImDrawVert *>(pFrameVertices->Map());
                    auto *pIndexDst = static_cast<ImDrawIdx *>(pFrameIndices->Map());
                    for (int n = 0; n < pDrawData->CmdListsCount; ++n)
                    {
                        const ImDrawList *pList = pDrawData->CmdLists[n];
                        std::memcpy(pVertexDst, pList->VtxBuffer.Data, pList->VtxBuffer.size_in_bytes());
                        std::memcpy(pIndexDst, pList->IdxBuffer.Data, pList->IdxBuffer.size_in_bytes());
                        pVertexDst += pList->VtxBuffer.Size;
                        pIndexDst += pList->IdxBuffer.Size;
                    }
                    pFrameVertices->Unmap();
                    pFrameIndices->Unmap();
                }

                pipeline.ImportFrameResources(
                    RenderPipelineFrameResources{.pPresent = swapchain.GetImageResource(frame->imageIndex),
                                                 .pUIVertices = pFrameVertices,
                                                 .pUIIndices = pFrameIndices,
                                                 .pEnvMap = pFrameEnvMap});
                pipeline.Build();
                // The graph waits on the acquired image and signals the frame's renderFinished + fence,
                // which is what FrameSync presents and reuses.
                pipeline.Execute(frameSync.ExecuteInfo(*frame));

                const VkResult presentResult = frameSync.Present(*frame);
                if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR)
                {
                    recreateSwapchain();
                }

                ImGui::Update();
            }

            VK_ASSERT(vkDeviceWaitIdle(GetRendererDevice()->GetDevice()));
            swapchain.DestroySwapchain();
        }

        // The app owns the surface now (the swapchain was created with bOwnSurface=false). It must go before
        // the instance, or validation reports it as a child object left behind.
        vkDestroySurfaceKHR(GetRendererDevice()->GetInstance(), surface, nullptr);

        std::cout << "Closing window, wait for device to finish..." << std::endl;
        VK_ASSERT(vkDeviceWaitIdle(GetRendererDevice()->GetDevice()));
        std::cout << "Device finished" << std::endl;

        // Destroy managers
        GetMaterialManager()->DestroyMaterials();
        GetGeometryManager()->Destroy();
        GetSamplerManager()->destroySamplers();
        GetTextureResourceManager()->Destroy();
    }
    cleanup();
    SetRendererMemoryAllocator(nullptr);
    SetRendererDevice(nullptr);
    return 0;
}
