#pragma once
/// @file
/// @brief CPU-side RGBA8 resolution reduction and mip-chain generation.
///
/// Kept free of Vulkan types so the filter and the dimension rules are testable without a device. The
/// texture loader uploads the returned levels into one image; the first level may already be reduced
/// when a maximum texture dimension is requested.

#include <cstdint>
#include <vector>

namespace Muyo
{
/// One tightly packed RGBA8 level. Pixels are four bytes, row-major, top-left origin.
struct TextureMipLevel
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

/// Downscale to fit `maxDimension` (repeatedly halving), then generate a full mip chain to 1x1.
///
/// The box filter averages source pixels whose regions overlap each destination pixel; every source
/// pixel contributes to a level, including the last row/column of an odd dimension. Dimensions follow
/// the Vulkan mip rule `max(1, floor(size / 2))` after the optional reduction, so the count is the
/// number of levels an image created at that size can hold.
///
/// @param pixels Tightly packed RGBA8 source data.
/// @param width Source width; must be non-zero.
/// @param height Source height; must be non-zero.
/// @param maxDimension Maximum edge length after the optional reduction, or 0 to leave the source size.
/// @return Levels starting at the (possibly reduced) base level and ending at 1x1.
/// @throws std::invalid_argument for null pixels or zero dimensions.
std::vector<TextureMipLevel> BuildTextureMipChain(const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height,
                                                  std::uint32_t maxDimension = 0);
}  // namespace Muyo
