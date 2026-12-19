// CPU-only mip-chain tests: sizes, coverage of odd dimensions, and the max-dimension reduction.

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "TextureMips.h"

namespace
{
using Muyo::TextureMipLevel;

std::vector<std::uint8_t> MakeImage(std::uint32_t width, std::uint32_t height, std::uint8_t base)
{
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    for (std::uint32_t y = 0; y < height; ++y)
    {
        for (std::uint32_t x = 0; x < width; ++x)
        {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4;
            pixels[offset + 0] = static_cast<std::uint8_t>(base + x);
            pixels[offset + 1] = static_cast<std::uint8_t>(base + y);
            pixels[offset + 2] = static_cast<std::uint8_t>(base + x + y);
            pixels[offset + 3] = 255;
        }
    }
    return pixels;
}
}  // namespace

TEST_CASE("TextureMips: a 2x2 average reaches one level with rounded channel means", "[TextureMips]")
{
    const std::vector<std::uint8_t> pixels{
        255, 0,   0,   255,  // red
        0,   255, 0,   255,  // green
        0,   0,   255, 255,  // blue
        255, 255, 255, 255,
    };
    const std::vector<TextureMipLevel> levels = Muyo::BuildTextureMipChain(pixels.data(), 2, 2);
    REQUIRE(levels.size() == 2);
    CHECK(levels[0].width == 2);
    CHECK(levels[0].height == 2);
    CHECK(levels[0].pixels == pixels);
    CHECK(levels[1].width == 1);
    CHECK(levels[1].height == 1);
    REQUIRE(levels[1].pixels.size() == 4);
    CHECK(levels[1].pixels[0] == 128);
    CHECK(levels[1].pixels[1] == 128);
    CHECK(levels[1].pixels[2] == 128);
    CHECK(levels[1].pixels[3] == 255);
}

TEST_CASE("TextureMips: dimensions follow Vulkan's floor-halving mip rule", "[TextureMips]")
{
    const std::vector<std::uint8_t> pixels = MakeImage(8, 4, 10);
    const std::vector<TextureMipLevel> levels = Muyo::BuildTextureMipChain(pixels.data(), 8, 4);
    REQUIRE(levels.size() == 4);
    CHECK(levels[0].width == 8);
    CHECK(levels[0].height == 4);
    CHECK(levels[1].width == 4);
    CHECK(levels[1].height == 2);
    CHECK(levels[2].width == 2);
    CHECK(levels[2].height == 1);
    CHECK(levels[3].width == 1);
    CHECK(levels[3].height == 1);
    CHECK(levels[3].pixels[3] == 255);
}

TEST_CASE("TextureMips: odd source columns contribute to the final level", "[TextureMips]")
{
    // Three columns reduce to one; a naive 2x2 box would drop the third column and report 50 instead
    // of 100 for the red channel.
    const std::vector<std::uint8_t> pixels{0, 0, 0, 255, 100, 0, 0, 255, 200, 0, 0, 255};
    const std::vector<TextureMipLevel> levels = Muyo::BuildTextureMipChain(pixels.data(), 3, 1);
    REQUIRE(levels.size() == 2);
    CHECK(levels[0].width == 3);
    CHECK(levels[0].height == 1);
    CHECK(levels[1].width == 1);
    CHECK(levels[1].height == 1);
    CHECK(levels[1].pixels[0] == 100);
    CHECK(levels[1].pixels[3] == 255);
}

TEST_CASE("TextureMips: the maximum dimension reduces the base level before the chain", "[TextureMips]")
{
    const std::vector<std::uint8_t> pixels = MakeImage(8, 4, 20);
    const std::vector<TextureMipLevel> capped = Muyo::BuildTextureMipChain(pixels.data(), 8, 4, 4);
    REQUIRE(capped.size() == 3);
    CHECK(capped[0].width == 4);
    CHECK(capped[0].height == 2);
    CHECK(capped[1].width == 2);
    CHECK(capped[1].height == 1);
    CHECK(capped[2].width == 1);
    CHECK(capped[2].height == 1);

    const std::vector<TextureMipLevel> uncapped = Muyo::BuildTextureMipChain(pixels.data(), 8, 4, 64);
    CHECK(uncapped.size() == 4);
    CHECK(uncapped[0].width == 8);
}

TEST_CASE("TextureMips: invalid source geometry is rejected", "[TextureMips]")
{
    const std::vector<std::uint8_t> pixels(4, 0);
    CHECK_THROWS_AS(Muyo::BuildTextureMipChain(nullptr, 1, 1), std::invalid_argument);
    CHECK_THROWS_AS(Muyo::BuildTextureMipChain(pixels.data(), 0, 1), std::invalid_argument);
    CHECK_THROWS_AS(Muyo::BuildTextureMipChain(pixels.data(), 1, 0), std::invalid_argument);
}
