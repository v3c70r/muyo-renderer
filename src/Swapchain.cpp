#include "Swapchain.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>

#include "RenderDeviceHandles.h"
#include "RenderResourceManager.h"
#include "VkRenderDevice.h"

namespace Muyo
{

Swapchain::~Swapchain()
{
    // Only a surface this object owns. A host that created the surface for its device and handed a
    // non-owning reference here destroys it itself.
    if (m_bOwnsSurface && m_surface != VK_NULL_HANDLE)
    {
        vkDestroySurfaceKHR(GetRendererDevice()->GetInstance(), m_surface, nullptr);
    }
}
void Swapchain::CreateSwapchain(const VkSurfaceKHR& surface, const VkSurfaceFormatKHR& surfaceFormat,
                                const VkPresentModeKHR& presentMode, uint32_t numBuffers, bool bOwnSurface,
                                VkExtent2D requestedExtent)
{
    if (m_surface == VK_NULL_HANDLE)
    {
        m_surface = surface;
        m_bOwnsSurface = bOwnSurface;
    }

    SwapchainSupportDetails swapchainSupport = QuerySwapchainSupport();
    const VkSurfaceCapabilitiesKHR& caps = swapchainSupport.capabilities;
    // A window surface reports its extent here. A headless surface reports the special
    // "application chooses" value (0xFFFFFFFF), so fall back to a default clamped to what it allows.
    m_swapchainExtent = caps.currentExtent;
    if (m_swapchainExtent.width == std::numeric_limits<uint32_t>::max() ||
        m_swapchainExtent.height == std::numeric_limits<uint32_t>::max())
    {
        // The surface lets the application choose its size. Wayland reports the sentinel where X11
        // reports the window size, so the fallback must be the caller's window size - a fixed default
        // would not match the render area the passes were created for.
        const VkExtent2D requested =
            requestedExtent.width > 0 && requestedExtent.height > 0 ? requestedExtent : VkExtent2D{1280, 720};
        m_swapchainExtent = {std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width),
                             std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height)};
    }
    if (m_swapchainExtent.width == 0 || m_swapchainExtent.height == 0)
    {
        throw std::runtime_error("Swapchain: the surface reports a zero extent, so there is nothing to present to.");
    }

    m_swapchainFormat = surfaceFormat;

    // Runtime checks, not asserts: a surface that offers no usable configuration is input, and a Release
    // build must still say so rather than create a swapchain the driver will reject (AGENTS section 3).
    if (caps.minImageCount == 0)
    {
        throw std::runtime_error("Swapchain: the surface reports no supported image count.");
    }
    // A request below the minimum is a caller saying "at least this many", so clamp up - the Vulkan
    // convention for minImageCount. Above-maximum stays a throw below: exceeding a cap is a real mistake,
    // and silently shrinking a caller's request would hide it.
    if (numBuffers < caps.minImageCount)
    {
        numBuffers = caps.minImageCount;
    }
    if (caps.maxImageCount != 0 && numBuffers > caps.maxImageCount)
    {
        throw std::runtime_error("Swapchain: " + std::to_string(numBuffers) +
                                 " images requested, but the surface allows at most " +
                                 std::to_string(caps.maxImageCount) + ".");
    }

    // Take TRANSFER_SRC/DST when the surface offers them: a caller copies the presented image out for a
    // readback, and a test clears it before presenting. COLOR_ATTACHMENT is the one required bit.
    VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
    {
        imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
    {
        imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }

    // OPAQUE is preferred; a headless surface may offer only another mode, so pick from what it reports.
    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0)
    {
        if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
        {
            compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        }
        else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
        {
            compositeAlpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        }
        else
        {
            compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        }
    }

    VkSwapchainCreateInfoKHR createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = m_surface;
    createInfo.minImageCount = numBuffers;
    createInfo.imageFormat = m_swapchainFormat.format;
    createInfo.imageColorSpace = m_swapchainFormat.colorSpace;
    createInfo.imageExtent = m_swapchainExtent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = imageUsage;

    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;

    createInfo.preTransform = caps.currentTransform;
    createInfo.compositeAlpha = compositeAlpha;

    createInfo.presentMode = presentMode;
    // Don't care about the window above us
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = VK_NULL_HANDLE;

    VK_ASSERT(vkCreateSwapchainKHR(GetRendererDevice()->GetDevice(), &createInfo, nullptr, &m_swapchain));

    // Get swap chain images;
    uint32_t imageCount = 0;
    VK_ASSERT(vkGetSwapchainImagesKHR(GetRendererDevice()->GetDevice(), m_swapchain, &imageCount, nullptr));
    // Names are generated from the count the driver returned, not a fixed list: `minImageCount` is a
    // minimum, so it may hand back more than requested.
    m_swapchainResourceNames.clear();
    m_swapchainResourceNames.reserve(imageCount);
    for (uint32_t i = 0; i < imageCount; ++i)
    {
        m_swapchainResourceNames.push_back("swapchainImage" + std::to_string(i));
    }
    m_swapchainImages.resize(imageCount);
    VK_ASSERT(
        vkGetSwapchainImagesKHR(GetRendererDevice()->GetDevice(), m_swapchain, &imageCount, m_swapchainImages.data()));
    m_swapchainImageResources.resize(imageCount);
    m_swapchainImageViews.resize(imageCount);
    // Create swapchain image views
    for (uint32_t i = 0; i < imageCount; i++)
    {
        m_swapchainImageResources[i] = GetRenderResourceManager()->GetSwapchainImageResource(
            m_swapchainResourceNames[i], m_swapchainImages[i], createInfo.imageExtent, m_swapchainFormat.format);
        m_swapchainImageViews[i] = m_swapchainImageResources[i]->getView();
    }
}

void Swapchain::DestroySwapchain()
{
    // Wait for all swapchain images are consumed ?? Is it safe?
    vkDeviceWaitIdle(GetRendererDevice()->GetDevice());

    for (size_t i = 0; i < m_swapchainImageResources.size(); i++)
    {
        GetRenderResourceManager()->RemoveResource(m_swapchainResourceNames[i]);
    }
    m_swapchainImageResources.clear();
    m_swapchainImages.clear();
    m_swapchainImageViews.clear();
    vkDestroySwapchainKHR(GetRendererDevice()->GetDevice(), m_swapchain, nullptr);
    m_swapchain = VK_NULL_HANDLE;
}

VkResult Swapchain::AcquireNextImage(VkSemaphore semaphore, uint32_t& outImageIndex)
{
    return vkAcquireNextImageKHR(GetRendererDevice()->GetDevice(), m_swapchain, std::numeric_limits<uint64_t>::max(),
                                 semaphore, VK_NULL_HANDLE, &outImageIndex);
}

uint32_t Swapchain::GetNextImage(VkSemaphore& semaphore)
{
    uint32_t imageIndex = 0;
    AcquireNextImage(semaphore, imageIndex);
    return imageIndex;
}

Swapchain::SwapchainSupportDetails Swapchain::QuerySwapchainSupport()
{
    Swapchain::SwapchainSupportDetails details;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(GetRendererDevice()->GetPhysicalDevice(), m_surface,
                                              &details.capabilities);

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(GetRendererDevice()->GetPhysicalDevice(), m_surface, &formatCount, nullptr);
    if (formatCount == 0) throw std::runtime_error("Swapchain: the surface reports no supported formats.");
    details.formats.resize(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(GetRendererDevice()->GetPhysicalDevice(), m_surface, &formatCount,
                                         details.formats.data());

    uint32_t presentCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(GetRendererDevice()->GetPhysicalDevice(), m_surface, &presentCount,
                                              nullptr);
    if (presentCount == 0) throw std::runtime_error("Swapchain: the surface reports no supported present modes.");
    details.presentModes.resize(presentCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(GetRendererDevice()->GetPhysicalDevice(), m_surface, &presentCount,
                                              details.presentModes.data());

    return details;
}

}  // namespace Muyo
