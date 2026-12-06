#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/PlatformServices.hpp"
#include <vector>

namespace g68 {

enum class TextureFormat : u32 {
    R8G8B8A8_SRGB = 0,
    R8G8B8A8_UNORM = 1,
    ASTC_4x4_SRGB = 2,
    ASTC_4x4_UNORM = 3,
    ASTC_6x6_SRGB = 4,
    ASTC_6x6_UNORM = 5,
    R8_UNORM = 6,
};

struct TextureMip {
    u32 width = 0;
    u32 height = 0;
    u32 offset = 0;
    u32 size = 0;
};

struct ImageData {
    u32 width = 0;
    u32 height = 0;
    TextureFormat format = TextureFormat::R8G8B8A8_UNORM;
    std::vector<u8> pixels;
    std::vector<TextureMip> mips;
};

// Mipmapped 6-face RGBA16F prefiltered specular IBL cubemap generated once at startup.
struct CubemapMipLevel {
    u32 size = 0;
    u32 byteOffset = 0;   // Byte offset into `bytes` for face 0 of this mip
    u32 faceByteSize = 0; // Byte size of a single face (size * size * 8 bytes)
};

struct CubemapData {
    u32 baseSize = 0;
    u32 mipLevels = 0;
    std::vector<u8> bytes; // Tightly packed IEEE-754 float16 RGBA (8 bytes/texel), face-major per mip
    std::vector<CubemapMipLevel> mips;
};

class TextureLoader {
public:
    static bool isAstcFormat(TextureFormat fmt) noexcept {
        return fmt == TextureFormat::ASTC_4x4_SRGB ||
               fmt == TextureFormat::ASTC_4x4_UNORM ||
               fmt == TextureFormat::ASTC_6x6_SRGB ||
               fmt == TextureFormat::ASTC_6x6_UNORM;
    }

    // Loads .ktx2 (ASTC/RGBA8) or PNG/JPG via stb_image from platform assets.
    // If astcSupported is false and an ASTC .ktx2 is encountered, attempts fallback PNG/JPG.
    static bool loadFromAsset(const PlatformServices& platform,
                              const std::string& relativePath,
                              bool srgb,
                              bool astcSupported,
                              ImageData& outImage);

    // Parses an in-memory .ktx2 buffer (supports VK_FORMAT_ASTC_4x4 / 6x6 and RGBA8) with all mip levels.
    static bool parseKtx2(const u8* data, size_t size, bool srgbFallback, ImageData& outImage);

    // Parses an in-memory PNG/JPG/TGA buffer via stb_image and generates mipmaps.
    static bool parseStb(const u8* data, size_t size, bool srgb, ImageData& outImage);

    // Generates a full box-filtered RGBA8 mipmap chain in-place (sRGB-aware for SRGB images).
    static void generateRgba8Mips(ImageData& image);

    // Procedural GGX-prefiltered HDR environment cubemap (6 faces x 5 mips, RGBA16F) built once at startup.
    static CubemapData makePrefilteredEnvCubemap(u32 baseSize = 64);

    // Procedural PBR & fallback lightmap textures (lightweight, mipmapped).
    static ImageData makeSolidColor(u8 r, u8 g, u8 b, u8 a, bool srgb);
    static ImageData makeConcreteAlbedo(u32 size = 256);
    static ImageData makeConcreteNormal(u32 size = 256);
    static ImageData makeConcreteMR(u32 size = 256, u8 roughness = 205, u8 metallic = 10);
    static ImageData makeGridFloorAlbedo(u32 size = 256);
    static ImageData makeMetalCrateAlbedo(u32 size = 256);
    static ImageData makeMetalCrateMR(u32 size = 256);
    static ImageData makeProceduralLightmap(u32 size = 256);
};

} // namespace g68
