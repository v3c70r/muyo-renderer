#pragma once
/// @file
/// @brief Internal FNV-1a helpers shared by the mesh package reader/writer and the compiler.
///
/// Not part of the renderer-facing API. The package format documents FNV-1a 64 for its hashes, so
/// this header is the single implementation of that arithmetic.

#include <cstddef>
#include <cstdint>
#include <span>

namespace Muyo::Assets::Detail
{
inline constexpr std::uint64_t kFnv1aOffset = 0xcbf29ce484222325ULL;
inline constexpr std::uint64_t kFnv1aPrime = 0x100000001b3ULL;

/// @param hash Starting FNV-1a state.
/// @param data Bytes to fold in.
/// @param size Number of bytes.
/// @return Updated hash state.
inline std::uint64_t HashBytes(std::uint64_t hash, const void* data, std::size_t size)
{
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= kFnv1aPrime;
    }
    return hash;
}

/// @param hash Starting FNV-1a state.
/// @param bytes Bytes to fold in.
/// @return Updated hash state.
inline std::uint64_t HashBytes(std::uint64_t hash, std::span<const std::uint8_t> bytes)
{
    return HashBytes(hash, bytes.data(), bytes.size());
}

/// Hash a byte range while omitting one embedded field. The mesh package uses this so its checksum
/// can cover the entire file including the header without hashing the checksum field itself.
/// @param bytes Bytes to hash.
/// @param skipOffset Offset of the field to omit.
/// @param skipSize Size of the field to omit.
/// @return The FNV-1a 64 digest.
inline std::uint64_t HashSkipping(std::span<const std::uint8_t> bytes, std::size_t skipOffset, std::size_t skipSize)
{
    std::uint64_t hash = HashBytes(kFnv1aOffset, bytes.data(), skipOffset);
    hash = HashBytes(hash, bytes.data() + skipOffset + skipSize, bytes.size() - skipOffset - skipSize);
    return hash;
}
}  // namespace Muyo::Assets::Detail
