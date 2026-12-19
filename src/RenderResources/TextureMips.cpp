#include "TextureMips.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace Muyo
{
namespace
{
TextureMipLevel Downsample(const TextureMipLevel& source)
{
    TextureMipLevel result;
    result.width = std::max(1U, source.width / 2U);
    result.height = std::max(1U, source.height / 2U);
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(result.width) * result.height;
    if (pixelCount > std::numeric_limits<std::size_t>::max() / 4)
    {
        throw std::invalid_argument("BuildTextureMipChain: level size does not fit this address space");
    }
    result.pixels.resize(static_cast<std::size_t>(pixelCount) * 4);

    for (std::uint32_t y = 0; y < result.height; ++y)
    {
        // The destination row covers this half-open interval of source rows. Using the ratio rather
        // than `2 * y` means odd sizes reduce to floor(size / 2) as Vulkan's mip rules require while
        // every source row still contributes to one destination row.
        const std::uint32_t sy0 =
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(y) * source.height / result.height);
        const std::uint32_t sy1 =
            static_cast<std::uint32_t>(static_cast<std::uint64_t>(y + 1) * source.height / result.height);
        for (std::uint32_t x = 0; x < result.width; ++x)
        {
            const std::uint32_t sx0 =
                static_cast<std::uint32_t>(static_cast<std::uint64_t>(x) * source.width / result.width);
            const std::uint32_t sx1 =
                static_cast<std::uint32_t>(static_cast<std::uint64_t>(x + 1) * source.width / result.width);
            std::uint32_t sum[4] = {0, 0, 0, 0};
            for (std::uint32_t sy = sy0; sy < sy1; ++sy)
            {
                for (std::uint32_t sx = sx0; sx < sx1; ++sx)
                {
                    const std::size_t offset = (static_cast<std::size_t>(sy) * source.width + sx) * 4;
                    for (int channel = 0; channel < 4; ++channel)
                    {
                        sum[channel] += source.pixels[offset + channel];
                    }
                }
            }
            const std::uint32_t count = (sx1 - sx0) * (sy1 - sy0);
            const std::size_t dstOffset = (static_cast<std::size_t>(y) * result.width + x) * 4;
            for (int channel = 0; channel < 4; ++channel)
            {
                result.pixels[dstOffset + channel] = static_cast<std::uint8_t>((sum[channel] + count / 2U) / count);
            }
        }
    }
    return result;
}
}  // namespace

std::vector<TextureMipLevel> BuildTextureMipChain(const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height,
                                                  std::uint32_t maxDimension)
{
    if (pixels == nullptr)
    {
        throw std::invalid_argument("BuildTextureMipChain: pixels is null");
    }
    if (width == 0 || height == 0)
    {
        throw std::invalid_argument("BuildTextureMipChain: width and height must be non-zero");
    }
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(width) * height;
    if (pixelCount > std::numeric_limits<std::size_t>::max() / 4)
    {
        throw std::invalid_argument("BuildTextureMipChain: source size does not fit this address space");
    }
    TextureMipLevel current;
    current.width = width;
    current.height = height;
    current.pixels.resize(static_cast<std::size_t>(pixelCount) * 4);
    std::copy(pixels, pixels + static_cast<std::ptrdiff_t>(pixelCount) * 4, current.pixels.begin());

    while (maxDimension != 0 && (current.width > maxDimension || current.height > maxDimension))
    {
        current = Downsample(current);
    }

    std::vector<TextureMipLevel> levels;
    levels.push_back(std::move(current));
    while (levels.back().width > 1 || levels.back().height > 1)
    {
        levels.push_back(Downsample(levels.back()));
    }
    return levels;
}
}  // namespace Muyo
