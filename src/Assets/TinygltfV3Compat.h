#pragma once

#include <tiny_gltf_v3.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace Muyo::Detail
{
inline std::string Tg3String(const tg3_str &value)
{
    if (value.data == nullptr || value.len == 0)
    {
        return {};
    }
    return std::string(value.data, value.len);
}

inline bool Tg3StringEquals(const tg3_str &value, std::string_view expected)
{
    if (value.len != expected.size())
    {
        return false;
    }
    if (expected.empty())
    {
        return true;
    }
    return value.data != nullptr && std::memcmp(value.data, expected.data(), expected.size()) == 0;
}

inline int FindTg3Attribute(const tg3_primitive &primitive, std::string_view name)
{
    for (std::uint32_t i = 0; i < primitive.attributes_count; ++i)
    {
        if (Tg3StringEquals(primitive.attributes[i].key, name))
        {
            return primitive.attributes[i].value;
        }
    }
    return -1;
}

inline std::string FormatTg3Errors(const tg3_error_stack &errors, tg3_error_code code)
{
    std::string message;
    const std::uint32_t count = tg3_errors_count(&errors);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const tg3_error_entry *entry = tg3_errors_get(&errors, i);
        if (entry == nullptr || entry->severity != TG3_SEVERITY_ERROR || entry->message == nullptr)
        {
            continue;
        }
        if (!message.empty())
        {
            message += "; ";
        }
        if (entry->json_path != nullptr && entry->json_path[0] != '\0')
        {
            message += entry->json_path;
            message += ": ";
        }
        message += entry->message;
    }
    if (message.empty())
    {
        message = "tinygltf v3 error " + std::to_string(static_cast<int>(code));
    }
    return message;
}
}  // namespace Muyo::Detail
