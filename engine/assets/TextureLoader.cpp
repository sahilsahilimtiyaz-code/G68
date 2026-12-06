#include "engine/assets/TextureLoader.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace g68 {

namespace {

u32 readU32LE(const u8* p) noexcept {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

u64 readU64LE(const u8* p) noexcept {
    return static_cast<u64>(readU32LE(p)) |
           (static_cast<u64>(readU32LE(p + 4)) << 32);
}

u32 hash2D(u32 x, u32 y) noexcept {
    u32 h = x * 374761393u + y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

u8 clampU8(i32 v) noexcept {
    return static_cast<u8>(std::clamp(v, 0, 255));
}

} // namespace

bool TextureLoader::loadFromAsset(const PlatformServices& platform,
                                  const std::string& relativePath,
                                  bool srgb,
                                  bool astcSupported,
                                  ImageData& outImage) {
    std::vector<u8> bytes;
    if (!platform.readBinaryAsset(relativePath, bytes) || bytes.empty()) {
        return false;
    }
    if (bytes.size() >= 12 &&
        bytes[0] == 0xAB && bytes[1] == 0x4B && bytes[2] == 0x54 && bytes[3] == 0x58 &&
        bytes[4] == 0x20 && bytes[5] == 0x32 && bytes[6] == 0x30 && bytes[7] == 0xBB) {
        if (parseKtx2(bytes.data(), bytes.size(), srgb, outImage)) {
            if (!isAstcFormat(outImage.format) || astcSupported) {
                return true;
            }
            // Fallback to companion PNG/JPG if GPU lacks ASTC LDR support (e.g., desktop preview)
            const size_t dot = relativePath.rfind('.');
            if (dot != std::string::npos) {
                const std::string base = relativePath.substr(0, dot);
                for (const char* ext : {".png", ".jpg"}) {
                    std::vector<u8> fallbackBytes;
                    if (platform.readBinaryAsset(base + ext, fallbackBytes) &&
                        parseStb(fallbackBytes.data(), fallbackBytes.size(), srgb, outImage)) {
                        return true;
                    }
                }
            }
            return false;
        }
        return false;
    }
    return parseStb(bytes.data(), bytes.size(), srgb, outImage);
}

bool TextureLoader::parseKtx2(const u8* data, size_t size, bool srgbFallback, ImageData& outImage) {
    if (size < 80) {
        return false;
    }
    static constexpr u8 kKtx2Magic[12] = {
        0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A
    };
    if (std::memcmp(data, kKtx2Magic, 12) != 0) {
        return false;
    }

    const u32 vkFormat = readU32LE(data + 12);
    const u32 pixelWidth = readU32LE(data + 20);
    const u32 pixelHeight = std::max(1u, readU32LE(data + 24));
    const u32 levelCount = std::max(1u, readU32LE(data + 40));
    const u32 supercompression = readU32LE(data + 44);

    if (supercompression != 0 || pixelWidth == 0) {
        return false;
    }

    TextureFormat fmt = srgbFallback ? TextureFormat::R8G8B8A8_SRGB : TextureFormat::R8G8B8A8_UNORM;
    switch (vkFormat) {
        case 37:  fmt = TextureFormat::R8G8B8A8_UNORM; break;
        case 43:  fmt = TextureFormat::R8G8B8A8_SRGB;  break;
        case 157: fmt = TextureFormat::ASTC_4x4_UNORM; break;
        case 158: fmt = TextureFormat::ASTC_4x4_SRGB;  break;
        case 161: fmt = TextureFormat::ASTC_6x6_UNORM; break;
        case 162: fmt = TextureFormat::ASTC_6x6_SRGB;  break;
        default: return false;
    }

    const size_t levelIndexOffset = 80;
    const size_t levelIndexBytes = static_cast<size_t>(levelCount) * 24;
    if (size < levelIndexOffset + levelIndexBytes) {
        return false;
    }

    outImage.width = pixelWidth;
    outImage.height = pixelHeight;
    outImage.format = fmt;
    outImage.mips.clear();
    outImage.pixels.clear();

    u32 totalBytes = 0;
    std::vector<std::pair<u64, u32>> srcLevels;
    srcLevels.reserve(levelCount);

    for (u32 i = 0; i < levelCount; ++i) {
        const u8* entry = data + levelIndexOffset + static_cast<size_t>(i) * 24;
        const u64 byteOffset = readU64LE(entry + 0);
        const u64 byteLength = readU64LE(entry + 8);
        if (byteOffset + byteLength > size || byteLength == 0) {
            return false;
        }
        TextureMip mip{};
        mip.width = std::max(1u, pixelWidth >> i);
        mip.height = std::max(1u, pixelHeight >> i);
        mip.offset = totalBytes;
        mip.size = static_cast<u32>(byteLength);
        outImage.mips.push_back(mip);
        srcLevels.emplace_back(byteOffset, mip.size);
        totalBytes += mip.size;
    }

    outImage.pixels.resize(totalBytes);
    for (u32 i = 0; i < levelCount; ++i) {
        std::memcpy(outImage.pixels.data() + outImage.mips[i].offset,
                    data + srcLevels[i].first,
                    srcLevels[i].second);
    }
    return true;
}

void TextureLoader::generateRgba8Mips(ImageData& image) {
    if (image.width <= 1 && image.height <= 1) {
        return;
    }
    if (image.format != TextureFormat::R8G8B8A8_SRGB &&
        image.format != TextureFormat::R8G8B8A8_UNORM) {
        return;
    }
    const u32 baseSize = image.width * image.height * 4u;
    if (image.pixels.size() < baseSize) {
        return;
    }

    image.mips.clear();
    image.mips.push_back({image.width, image.height, 0, baseSize});
    image.pixels.resize(baseSize);

    u32 prevW = image.width;
    u32 prevH = image.height;
    u32 prevOffset = 0;

    while (prevW > 1 || prevH > 1) {
        const u32 nextW = std::max(1u, prevW >> 1);
        const u32 nextH = std::max(1u, prevH >> 1);
        const u32 nextSize = nextW * nextH * 4u;
        const u32 nextOffset = static_cast<u32>(image.pixels.size());
        image.pixels.resize(nextOffset + nextSize);

        const u8* src = image.pixels.data() + prevOffset;
        u8* dst = image.pixels.data() + nextOffset;

        for (u32 y = 0; y < nextH; ++y) {
            const u32 sy0 = std::min(prevH - 1, y * 2);
            const u32 sy1 = std::min(prevH - 1, y * 2 + 1);
            for (u32 x = 0; x < nextW; ++x) {
                const u32 sx0 = std::min(prevW - 1, x * 2);
                const u32 sx1 = std::min(prevW - 1, x * 2 + 1);

                const u8* p00 = src + (sy0 * prevW + sx0) * 4u;
                const u8* p10 = src + (sy0 * prevW + sx1) * 4u;
                const u8* p01 = src + (sy1 * prevW + sx0) * 4u;
                const u8* p11 = src + (sy1 * prevW + sx1) * 4u;

                u8* out = dst + (y * nextW + x) * 4u;
                for (int c = 0; c < 4; ++c) {
                    out[c] = static_cast<u8>((static_cast<u32>(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                }
            }
        }

        image.mips.push_back({nextW, nextH, nextOffset, nextSize});
        prevW = nextW;
        prevH = nextH;
        prevOffset = nextOffset;
    }
}

bool TextureLoader::parseStb(const u8* data, size_t size, bool srgb, ImageData& outImage) {
    int w = 0, h = 0, comp = 0;
    stbi_uc* decoded = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) {
            stbi_image_free(decoded);
        }
        return false;
    }

    outImage.width = static_cast<u32>(w);
    outImage.height = static_cast<u32>(h);
    outImage.format = srgb ? TextureFormat::R8G8B8A8_SRGB : TextureFormat::R8G8B8A8_UNORM;
    const u32 byteCount = outImage.width * outImage.height * 4u;
    outImage.pixels.assign(decoded, decoded + byteCount);
    stbi_image_free(decoded);
    generateRgba8Mips(outImage);
    return true;
}

ImageData TextureLoader::makeSolidColor(u8 r, u8 g, u8 b, u8 a, bool srgb) {
    ImageData img;
    img.width = 1;
    img.height = 1;
    img.format = srgb ? TextureFormat::R8G8B8A8_SRGB : TextureFormat::R8G8B8A8_UNORM;
    img.pixels = {r, g, b, a};
    img.mips = {{1, 1, 0, 4}};
    return img;
}

ImageData TextureLoader::makeConcreteAlbedo(u32 size) {
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_SRGB;
    img.pixels.resize(size * size * 4);

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const u32 n0 = hash2D(x, y) & 0xFFu;
            const u32 n1 = hash2D(x >> 2, y >> 2) & 0xFFu;
            const bool seam = (x % 128 < 2) || (y % 64 < 2);
            i32 val = 114 + static_cast<i32>(n0 % 22) + static_cast<i32>(n1 % 18) - 18;
            if (seam) {
                val -= 24;
            }
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = clampU8(val);
            img.pixels[idx + 1] = clampU8(val - 2);
            img.pixels[idx + 2] = clampU8(val - 5);
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeConcreteNormal(u32 size) {
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_UNORM;
    img.pixels.resize(size * size * 4);

    auto heightAt = [size](u32 x, u32 y) -> f32 {
        x %= size;
        y %= size;
        const f32 fine = static_cast<f32>(hash2D(x, y) & 0xFFu) / 255.0f;
        const bool seam = (x % 128 < 2) || (y % 64 < 2);
        return fine * 0.25f - (seam ? 0.45f : 0.0f);
    };

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const f32 dx = heightAt(x + 1, y) - heightAt((x + size - 1) % size, y);
            const f32 dy = heightAt(x, y + 1) - heightAt(x, (y + size - 1) % size);
            f32 nx = -dx * 1.4f;
            f32 ny = -dy * 1.4f;
            f32 nz = 1.0f;
            const f32 invLen = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
            nx *= invLen;
            ny *= invLen;
            nz *= invLen;

            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = clampU8(static_cast<i32>((nx * 0.5f + 0.5f) * 255.0f));
            img.pixels[idx + 1] = clampU8(static_cast<i32>((ny * 0.5f + 0.5f) * 255.0f));
            img.pixels[idx + 2] = clampU8(static_cast<i32>((nz * 0.5f + 0.5f) * 255.0f));
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeConcreteMR(u32 size, u8 roughness, u8 metallic) {
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_UNORM;
    img.pixels.resize(size * size * 4);

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const i32 jitter = static_cast<i32>(hash2D(x >> 1, y >> 1) & 31u) - 16;
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = 255;
            img.pixels[idx + 1] = clampU8(static_cast<i32>(roughness) + jitter);
            img.pixels[idx + 2] = metallic;
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeGridFloorAlbedo(u32 size) {
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_SRGB;
    img.pixels.resize(size * size * 4);

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const bool majorLine = (x < 3 || y < 3);
            const bool minorLine = ((x % 64) < 2 || (y % 64) < 2);
            const i32 grain = static_cast<i32>(hash2D(x, y) & 15u) - 7;
            i32 r = 68 + grain;
            i32 g = 72 + grain;
            i32 b = 76 + grain;
            if (majorLine) {
                r = 165;
                g = 128;
                b = 58;
            } else if (minorLine) {
                r = 92;
                g = 96;
                b = 102;
            }
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = clampU8(r);
            img.pixels[idx + 1] = clampU8(g);
            img.pixels[idx + 2] = clampU8(b);
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeMetalCrateAlbedo(u32 size) {
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_SRGB;
    img.pixels.resize(size * size * 4);

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const bool border = (x < 16 || y < 16 || x >= size - 16 || y >= size - 16);
            const bool rib = ((y % 32) < 4) && !border;
            const i32 noise = static_cast<i32>(hash2D(x, y) & 15u) - 8;
            i32 r = (border ? 72 : (rib ? 58 : 78)) + noise;
            i32 g = (border ? 78 : (rib ? 64 : 84)) + noise;
            i32 b = (border ? 68 : (rib ? 56 : 70)) + noise;
            if (!border && y > 24 && y < 40 && ((x + y) % 24 < 12)) {
                r = 188;
                g = 136;
                b = 42;
            }
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = clampU8(r);
            img.pixels[idx + 1] = clampU8(g);
            img.pixels[idx + 2] = clampU8(b);
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeMetalCrateMR(u32 size) {
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_UNORM;
    img.pixels.resize(size * size * 4);

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const bool border = (x < 16 || y < 16 || x >= size - 16 || y >= size - 16);
            const i32 jitter = static_cast<i32>(hash2D(x >> 1, y >> 1) & 15u) - 8;
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = 255;
            img.pixels[idx + 1] = clampU8((border ? 95 : 125) + jitter);
            img.pixels[idx + 2] = border ? 235 : 195;
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeProceduralLightmap(u32 size) {
    size = std::min(size, 512u);
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_SRGB;
    img.pixels.resize(size * size * 4);

    // World-mapped [-30..+30] top-down indirect sky/streetlamp bounce + perimeter contact AO
    for (u32 y = 0; y < size; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(size - 1);
        const f32 wz = (v - 0.5f) * 60.0f;
        for (u32 x = 0; x < size; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(size - 1);
            const f32 wx = (u - 0.5f) * 60.0f;

            // Cool sky fill baseline
            f32 r = 0.26f;
            f32 g = 0.31f;
            f32 b = 0.38f;
            f32 ao = 1.0f;

            // Warm tactical floodlights near mid-lane towers & central cover
            const f32 d1 = std::sqrt((wx + 10.0f) * (wx + 10.0f) + (wz + 12.0f) * (wz + 12.0f));
            const f32 d2 = std::sqrt((wx - 10.0f) * (wx - 10.0f) + (wz + 12.0f) * (wz + 12.0f));
            const f32 d3 = std::sqrt(wx * wx + (wz - 4.0f) * (wz - 4.0f));
            const f32 warm = std::exp(-d1 * 0.11f) * 0.55f +
                             std::exp(-d2 * 0.11f) * 0.55f +
                             std::exp(-d3 * 0.14f) * 0.35f;
            r += warm * 0.65f;
            g += warm * 0.44f;
            b += warm * 0.22f;

            // Contact AO near perimeter walls (+/-27m) and tower bases (+/-14m)
            const f32 wallEdge = std::max(std::abs(wx), std::abs(wz));
            if (wallEdge > 23.0f) {
                ao *= std::clamp(1.0f - (wallEdge - 23.0f) * 0.11f, 0.45f, 1.0f);
            }
            // Under central catwalk shadow (z around -14, |x| < 6)
            if (std::abs(wx) < 6.5f && std::abs(wz + 14.0f) < 3.0f) {
                ao *= 0.52f;
                r *= 0.65f;
                g *= 0.68f;
                b *= 0.78f;
            }

            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = clampU8(static_cast<i32>(std::clamp(r, 0.0f, 1.0f) * 255.0f));
            img.pixels[idx + 1] = clampU8(static_cast<i32>(std::clamp(g, 0.0f, 1.0f) * 255.0f));
            img.pixels[idx + 2] = clampU8(static_cast<i32>(std::clamp(b, 0.0f, 1.0f) * 255.0f));
            img.pixels[idx + 3] = clampU8(static_cast<i32>(std::clamp(ao, 0.0f, 1.0f) * 255.0f));
        }
    }
    generateRgba8Mips(img);
    return img;
}

} // namespace g68
