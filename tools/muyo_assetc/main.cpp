// muyo_assetc: compile the triangle primitives of a glTF/GLB scene into a versioned meshlet package.
//
// Usage: muyo_assetc <input.gltf|input.glb> -o <output.muyomesh> [--meshlet-vertices N]
//                    [--meshlet-triangles N] [--meshlet-mode flex|spatial]
//                    [--notice <credits_license.txt>]
//        muyo_assetc --inspect <package.muyomesh>

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>

#include "MeshPackage.h"
#include "MeshletCompiler.h"

namespace
{
void PrintUsage(std::ostream& out)
{
    out << "usage: muyo_assetc <input.gltf|input.glb> -o <output.muyomesh>\n"
           "                   [--meshlet-vertices N] [--meshlet-triangles N]\n"
           "                   [--meshlet-mode flex|spatial] [--notice <credits_license.txt>]\n"
           "       muyo_assetc --inspect <package.muyomesh>\n";
}

bool ParseUnsigned(std::string_view text, std::uint32_t& value)
{
    if (text.empty()) return false;
    std::uint64_t parsed = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        parsed > std::numeric_limits<std::uint32_t>::max())
    {
        return false;
    }
    value = static_cast<std::uint32_t>(parsed);
    return true;
}
}  // namespace

int main(int argc, char** argv)
{
    std::filesystem::path input;
    std::filesystem::path output;
    std::filesystem::path notice;
    Muyo::Assets::MeshletBuildOptions options;
    std::string modeName = "flex";
    bool inspect = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string argument = argv[i];
        if (argument == "--help" || argument == "-h")
        {
            PrintUsage(std::cout);
            return 0;
        }
        if (argument == "--inspect")
        {
            inspect = true;
            continue;
        }
        if (argument == "--notice")
        {
            if (++i >= argc)
            {
                std::cerr << "muyo_assetc: missing path after --notice\n";
                return 2;
            }
            notice = argv[i];
            continue;
        }
        if (argument == "-o" || argument == "--output")
        {
            if (++i >= argc)
            {
                std::cerr << "muyo_assetc: missing path after " << argument << '\n';
                return 2;
            }
            output = argv[i];
            continue;
        }
        if (argument == "--meshlet-vertices")
        {
            if (++i >= argc || !ParseUnsigned(argv[i], options.maxVertices))
            {
                std::cerr << "muyo_assetc: --meshlet-vertices expects an unsigned value\n";
                return 2;
            }
            continue;
        }
        if (argument == "--meshlet-triangles")
        {
            if (++i >= argc || !ParseUnsigned(argv[i], options.maxTriangles))
            {
                std::cerr << "muyo_assetc: --meshlet-triangles expects an unsigned value\n";
                return 2;
            }
            continue;
        }
        if (argument == "--meshlet-mode")
        {
            if (++i >= argc)
            {
                std::cerr << "muyo_assetc: missing value after --meshlet-mode\n";
                return 2;
            }
            modeName = argv[i];
            if (modeName == "flex" || modeName == "flexible")
            {
                options.mode = Muyo::Assets::MeshletBuildMode::Flexible;
            }
            else if (modeName == "spatial")
            {
                options.mode = Muyo::Assets::MeshletBuildMode::Spatial;
            }
            else
            {
                std::cerr << "muyo_assetc: unknown meshlet mode '" << modeName << "'\n";
                return 2;
            }
            continue;
        }
        if (!argument.empty() && argument[0] == '-')
        {
            std::cerr << "muyo_assetc: unknown option '" << argument << "'\n";
            PrintUsage(std::cerr);
            return 2;
        }
        if (!input.empty())
        {
            std::cerr << "muyo_assetc: more than one input scene was given\n";
            PrintUsage(std::cerr);
            return 2;
        }
        input = argument;
    }

    if (inspect)
    {
        if (input.empty() || !output.empty() || !notice.empty())
        {
            PrintUsage(std::cerr);
            return 2;
        }
    }
    else if (input.empty() || output.empty())
    {
        PrintUsage(std::cerr);
        return 2;
    }

    try
    {
        if (inspect)
        {
            const Muyo::Assets::MeshPackage package = Muyo::Assets::LoadMeshPackage(input);
            const auto& header = package.header;
            const std::uint32_t builderMode = header.builderFlags & Muyo::Assets::kMeshPackageBuilderModeMask;
            const std::uint32_t optimizeLevel =
                (header.builderFlags &
                 (Muyo::Assets::kMeshPackageBuilderOptimizeMask << Muyo::Assets::kMeshPackageBuilderOptimizeShift)) >>
                Muyo::Assets::kMeshPackageBuilderOptimizeShift;
            std::cout << "package " << input.string() << " is valid\n"
                      << "  format " << header.formatVersion << ", tool " << header.toolMajor << "." << header.toolMinor
                      << "." << header.toolPatch << ", content hash 0x" << std::hex << header.contentHash << std::dec
                      << "\n"
                      << "  profile: " << header.meshletMaxVertices << " vertices / " << header.meshletMaxTriangles
                      << " triangles, mode "
                      << (builderMode == Muyo::Assets::kMeshPackageBuilderModeSpatial ? "spatial" : "flex")
                      << ", optimize level " << optimizeLevel << "\n"
                      << "  meshes: " << header.meshCount << ", materials: " << header.materialCount
                      << ", vertices: " << header.vertexCount << ", indices: " << header.indexCount
                      << ", triangles: " << header.triangleCount << "\n"
                      << "  meshlets: " << header.meshletCount << ", meshlet vertices: " << header.meshletVertexCount
                      << ", meshlet triangles: " << header.meshletTriangleCount << "\n"
                      << "  source hash: 0x" << std::hex << header.sourceHash << std::dec << "\n";
            return 0;
        }

        const Muyo::Assets::MeshPackage package = Muyo::Assets::CompileGltfToMeshPackage(input, options);
        Muyo::Assets::SaveMeshPackage(package, output);
        const std::uintmax_t bytes = std::filesystem::file_size(output);
        std::cout << "wrote " << output.string() << " (" << bytes << " bytes)\n"
                  << "  profile: " << package.header.meshletMaxVertices << " vertices / "
                  << package.header.meshletMaxTriangles << " triangles, mode " << modeName << '\n'
                  << "  meshes: " << package.meshes.size() << ", materials: " << package.header.materialCount << '\n'
                  << "  vertices: " << package.vertices.size() << ", indices: " << package.indices.size()
                  << ", triangles: " << package.indices.size() / 3 << '\n'
                  << "  meshlets: " << package.meshlets.size()
                  << ", meshlet vertices: " << package.meshletVertexIndices.size()
                  << ", meshlet triangles: " << package.meshletTriangles.size() / 3 << '\n'
                  << "  source hash: 0x" << std::hex << package.header.sourceHash << std::dec << '\n';
        if (!notice.empty())
        {
            const std::filesystem::path noticeOutput = output.string() + ".NOTICE";
            std::filesystem::copy_file(notice, noticeOutput, std::filesystem::copy_options::overwrite_existing);
            std::cout << "  notice: " << noticeOutput.string() << " (from " << notice.string() << ")\n";
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "muyo_assetc: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
