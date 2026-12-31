#pragma once

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>

namespace CommandLineArgs
{
    inline std::filesystem::path resolveInputPath(const std::filesystem::path& originalCwd, const char* rawPath)
    {
        if(rawPath == nullptr || rawPath[0] == '\0') {
            return {};
        }

        const std::filesystem::path inputPath(rawPath);
        const std::filesystem::path resolved = inputPath.is_absolute()
            ? inputPath
            : (originalCwd / inputPath);
        return resolved.lexically_normal();
    }

    inline bool parseUintArg(const char* value, uint32_t& outValue)
    {
        if(value == nullptr || value[0] == '\0') return false;

        char* end = nullptr;
        const unsigned long parsed = std::strtoul(value, &end, 10);
        if(end == value || (end != nullptr && *end != '\0')) return false;
        if(parsed > std::numeric_limits<uint32_t>::max()) return false;

        outValue = static_cast<uint32_t>(parsed);
        return true;
    }
}
