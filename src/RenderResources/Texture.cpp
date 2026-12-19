#include "Texture.h"

#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

#include "../thirdparty/stb/stb_image.h"
#include "TextureMips.h"

namespace Muyo
{

static TextureResourceManager s_textureManager;

TextureResourceManager *GetTextureResourceManager() { return &s_textureManager; }

TextureResource::TextureResource() : m_textureSampler(VK_NULL_HANDLE) {}

TextureResource::~TextureResource()
{
    if (GetRendererDevice()->GetDevice() != VK_NULL_HANDLE)
    {
        vkDestroySampler(GetRendererDevice()->GetDevice(), m_textureSampler, nullptr);
    }
}

namespace
{
std::uint32_t CheckDimension(int value, const char* what)
{
    if (value <= 0)
    {
        throw std::invalid_argument(std::string("TextureResource: ") + what + " must be positive");
    }
    return static_cast<std::uint32_t>(value);
}
}  // namespace

void TextureResource::UploadLevels(const std::vector<UploadLevel>& levels)
{
    if (levels.empty())
    {
        throw std::invalid_argument("TextureResource: no mip levels to upload");
    }
    std::uint64_t stagingSize = 0;
    for (const UploadLevel& level : levels)
    {
        if (level.pixels == nullptr || level.width == 0 || level.height == 0)
        {
            throw std::invalid_argument("TextureResource: a mip level has no data or a zero extent");
        }
        stagingSize += static_cast<std::uint64_t>(level.width) * level.height * 4;
    }
    if (stagingSize > std::numeric_limits<std::size_t>::max())
    {
        throw std::invalid_argument("TextureResource: mip chain does not fit this address space");
    }

    VmaAllocation stagingAllocation;
    VkBuffer stagingBuffer;
    GetRendererMemoryAllocator()->AllocateBuffer(static_cast<std::size_t>(stagingSize),
                                                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY,
                                                 stagingBuffer, stagingAllocation, "Texture");
    void* pMappedMemory = nullptr;
    GetRendererMemoryAllocator()->MapBuffer(stagingAllocation, &pMappedMemory);
    auto* mapped = static_cast<std::uint8_t*>(pMappedMemory);
    std::vector<VkBufferImageCopy> regions;
    regions.reserve(levels.size());
    std::size_t offset = 0;
    for (std::size_t i = 0; i < levels.size(); ++i)
    {
        const UploadLevel& level = levels[i];
        const std::size_t byteCount = static_cast<std::size_t>(level.width) * level.height * 4;
        std::memcpy(mapped + offset, level.pixels, byteCount);
        VkBufferImageCopy region{};
        region.bufferOffset = offset;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = static_cast<std::uint32_t>(i);
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {level.width, level.height, 1};
        regions.push_back(region);
        offset += byteCount;
    }
    GetRendererMemoryAllocator()->UnmapBuffer(stagingAllocation);

    createImage(levels.front().width, levels.front().height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VMA_MEMORY_USAGE_GPU_ONLY,
                static_cast<std::uint32_t>(levels.size()));

    const std::uint32_t mipCount = static_cast<std::uint32_t>(levels.size());
    sTransitionImageLayout(m_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipCount);
    GetRendererDevice()->ExecuteImmediateCommand(
        [&](VkCommandBuffer commandBuffer)
        {
            vkCmdCopyBufferToImage(commandBuffer, stagingBuffer, m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   static_cast<std::uint32_t>(regions.size()), regions.data());
        });
    sTransitionImageLayout(m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           mipCount);
    GetRendererMemoryAllocator()->FreeBuffer(stagingBuffer, stagingAllocation);
    mInitImageView();
    mInitSampler();
}

void TextureResource::LoadPixels(void* pixels, int width, int height)
{
    if (pixels == nullptr)
    {
        throw std::invalid_argument("TextureResource::LoadPixels: pixels is null");
    }
    const UploadLevel level{static_cast<const std::uint8_t*>(pixels), CheckDimension(width, "width"),
                            CheckDimension(height, "height")};
    UploadLevels({level});
}

void TextureResource::LoadImageFile(const std::string& path, std::uint32_t maxTextureSize)
{
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *pixels = stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha);
    // A missing or unreadable file is input, not a programmer invariant: in Release the assert used to
    // disappear and the path ran `LoadPixels(nullptr, 0, 0)` into a 0x0 image. Throw so the caller gets
    // the path and the reason in every configuration.
    if (pixels == nullptr)
    {
        throw std::runtime_error("TextureResource::LoadImageFile: failed to load '" + path + "'");
    }
    try
    {
        const std::vector<TextureMipLevel> chain = BuildTextureMipChain(
            pixels, CheckDimension(width, "width"), CheckDimension(height, "height"), maxTextureSize);
        std::vector<UploadLevel> levels;
        levels.reserve(chain.size());
        for (const TextureMipLevel& level : chain)
        {
            levels.push_back(UploadLevel{level.pixels.data(), level.width, level.height});
        }
        UploadLevels(levels);
    }
    catch (...)
    {
        stbi_image_free(pixels);
        throw;
    }
    stbi_image_free(pixels);
}

}  // namespace Muyo
