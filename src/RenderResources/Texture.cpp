#include "Texture.h"

#include "../thirdparty/stb/stb_image.h"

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

void TextureResource::LoadPixels(void *pixels, int width, int height)
{
    // Upload pixels to staging buffer
    // Multiply in size_t: `int * int * 4` overflows before it widens (clang-tidy
    // bugprone-implicit-widening-of-multiplication-result, the #124 class).
    const size_t BUFFER_SIZE = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    VmaAllocation stagingAllocation;
    VkBuffer stagingBuffer;
    GetRendererMemoryAllocator()->AllocateBuffer(BUFFER_SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                                 VMA_MEMORY_USAGE_CPU_ONLY, stagingBuffer, stagingAllocation,
                                                 "Texture");

    void *pMappedMemory = nullptr;
    GetRendererMemoryAllocator()->MapBuffer(stagingAllocation, &pMappedMemory);
    memcpy(pMappedMemory, pixels, BUFFER_SIZE);
    GetRendererMemoryAllocator()->UnmapBuffer(stagingAllocation);

    createImage(width, height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VMA_MEMORY_USAGE_GPU_ONLY);

    // UNDEFINED -> DST_OPTIMAL
    sTransitionImageLayout(m_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    // Copy source to image
    mCopyBufferToImage(stagingBuffer, m_image, static_cast<uint32_t>(width), static_cast<uint32_t>(height));

    // DST_OPTIMAL -> SHADER_READ_ONLY
    sTransitionImageLayout(m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    GetRendererMemoryAllocator()->FreeBuffer(stagingBuffer, stagingAllocation);
    mInitImageView();
    mInitSampler();
}

void TextureResource::LoadImageFile(const std::string &path)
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
    LoadPixels(static_cast<void *>(pixels), width, height);
    stbi_image_free(pixels);
}

}  // namespace Muyo
