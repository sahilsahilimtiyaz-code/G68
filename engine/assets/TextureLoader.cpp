#include "engine/assets/TextureLoader.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include <stb_image.h>

#include <glm/glm.hpp>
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

f32 srgbByteToLinear(u8 c) noexcept {
    const f32 x = static_cast<f32>(c) / 255.0f;
    return (x <= 0.04045f) ? (x / 12.92f) : std::pow((x + 0.055f) / 1.055f, 2.4f);
}

u8 linearToSrgbByte(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    const f32 s = (x <= 0.0031308f) ? (x * 12.92f) : (1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f);
    return clampU8(static_cast<i32>(s * 255.0f + 0.5f));
}

// IEEE-754 float32 -> float16 converter for HDR RGBA16F IBL cubemap upload
u16 floatToHalf(f32 value) noexcept {
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const u32 sign = (bits >> 16) & 0x8000u;
    const i32 exp = static_cast<i32>((bits >> 23) & 0xFFu) - 127 + 15;
    u32 mant = bits & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) {
            return static_cast<u16>(sign);
        }
        mant = (mant | 0x00800000u) >> (1 - exp);
        return static_cast<u16>(sign | ((mant + 0x00001000u) >> 13));
    }
    if (exp >= 31) {
        return static_cast<u16>(sign | 0x7BFFu); // Clamp to finite max half (~65504)
    }
    return static_cast<u16>(sign | (static_cast<u32>(exp) << 10) | ((mant + 0x00001000u) >> 13));
}

f32 radicalInverseVdC(u32 bits) noexcept {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return static_cast<f32>(bits) * 2.3283064365386963e-10f;
}

glm::vec3 cubemapFaceDir(u32 face, f32 u, f32 v) noexcept {
    // Standard Vulkan / OpenGL cubemap face basis (+X, -X, +Y, -Y, +Z, -Z)
    glm::vec3 d(0.0f);
    switch (face) {
        case 0: d = { 1.0f,    -v,    -u}; break; // +X
        case 1: d = {-1.0f,    -v,     u}; break; // -X
        case 2: d = {    u,  1.0f,     v}; break; // +Y
        case 3: d = {    u, -1.0f,    -v}; break; // -Y
        case 4: d = {    u,    -v,  1.0f}; break; // +Z
        default: d = {  -u,    -v, -1.0f}; break; // -Z
    }
    return glm::normalize(d);
}

// Tactical urban environment radiance function:
// Combines cool sky dome, warm sunlit concrete ground bounce, crisp urban skyline contrast bands,
// and HDR sun + cool sky fill lobes so gunmetal catches realistic light/dark reflection breaks.
glm::vec3 evalTacticalUrbanEnv(glm::vec3 dir) noexcept {
    const glm::vec3 sunDir = glm::normalize(glm::vec3(0.45f, 0.80f, 0.38f));
    const glm::vec3 fillDir = glm::normalize(glm::vec3(-0.62f, 0.54f, -0.56f));
    const f32 up = dir.y;
    const f32 mu = std::max(glm::dot(dir, sunDir), 0.0f);

    const glm::vec3 zenithCol(0.14f, 0.25f, 0.46f);
    const glm::vec3 midSkyCol(0.38f, 0.52f, 0.70f);
    const glm::vec3 horizonCool(0.66f, 0.70f, 0.75f);
    const glm::vec3 horizonWarm(0.96f, 0.72f, 0.48f);
    const glm::vec3 groundSunlit(0.32f, 0.29f, 0.25f);
    const glm::vec3 groundNadir(0.15f, 0.15f, 0.16f);

    glm::vec3 col(0.0f);
    if (up >= 0.0f) {
        const f32 tMid = glm::smoothstep(0.0f, 0.30f, up);
        const f32 tZen = glm::smoothstep(0.22f, 0.88f, up);
        col = glm::mix(horizonCool, midSkyCol, tMid);
        col = glm::mix(col, zenithCol, tZen);

        // Warm Mie scatter band toward sun along horizon
        const f32 hBand = std::exp(-up * 6.5f);
        col += horizonWarm * (std::pow(mu, 3.0f) * hBand * 0.65f);

        // High-contrast urban skyline silhouettes (creates crisp dark/light metallic bands on gun receivers)
        const f32 az = std::atan2(dir.z, dir.x);
        const f32 bldgHeight = 0.055f +
            0.055f * std::max(0.0f, std::sin(az * 4.0f + 0.4f)) +
            0.045f * std::max(0.0f, std::cos(az * 7.0f - 1.1f)) +
            0.030f * std::max(0.0f, std::sin(az * 13.0f + 2.2f));
        const f32 bldgMask = 1.0f - glm::smoothstep(bldgHeight - 0.015f, bldgHeight + 0.015f, up);
        const f32 sunFacing = 0.5f + 0.5f * glm::dot(glm::normalize(glm::vec3(dir.x, 0.0f, dir.z)),
                                                     glm::normalize(glm::vec3(sunDir.x, 0.0f, sunDir.z)));
        const glm::vec3 bldgCol = glm::mix(glm::vec3(0.09f, 0.11f, 0.14f), glm::vec3(0.26f, 0.24f, 0.22f), sunFacing);
        col = glm::mix(col, bldgCol, bldgMask * 0.88f);
    } else {
        // Warm sunlit concrete/asphalt ground bounce so weapon undersides never crush to black
        const f32 tDown = glm::smoothstep(0.0f, -0.55f, up);
        col = glm::mix(groundSunlit, groundNadir, tDown);
        // Subtle sunlit concrete bounce patch on ground opposite sun
        const f32 bounce = std::pow(std::max(glm::dot(glm::normalize(glm::vec3(dir.x, -0.25f, dir.z)), -sunDir), 0.0f), 2.0f);
        col += glm::vec3(0.14f, 0.12f, 0.09f) * bounce * (1.0f - tDown * 0.5f);
    }

    // Crisp HDR sun specular highlight + cool opposite sky window fill
    const f32 sunCore = std::pow(mu, 96.0f) * 5.8f + std::pow(mu, 18.0f) * 1.1f;
    col += glm::vec3(1.0f, 0.92f, 0.78f) * sunCore;

    const f32 fillDot = std::max(glm::dot(dir, fillDir), 0.0f);
    col += glm::vec3(0.45f, 0.64f, 0.92f) * (std::pow(fillDot, 6.0f) * 0.55f);

    return col;
}

glm::vec3 importanceSampleGGX(glm::vec2 xi, glm::vec3 N, f32 roughness) noexcept {
    constexpr f32 kPi = 3.14159265359f;
    const f32 a = roughness * roughness;
    const f32 phi = 2.0f * kPi * xi.x;
    const f32 cosTheta = std::sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
    const f32 sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));

    const glm::vec3 H(std::cos(phi) * sinTheta, std::sin(phi) * sinTheta, cosTheta);
    const glm::vec3 up = (std::abs(N.z) < 0.999f) ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 tangent = glm::normalize(glm::cross(up, N));
    const glm::vec3 bitangent = glm::cross(N, tangent);
    return glm::normalize(tangent * H.x + bitangent * H.y + N * H.z);
}

} // namespace

CubemapData TextureLoader::makePrefilteredEnvCubemap(u32 baseSize) {
    baseSize = std::clamp(baseSize, 16u, 128u);
    CubemapData cube;
    cube.baseSize = baseSize;
    cube.mipLevels = 5; // mip 0..4 -> roughness 0.00, 0.25, 0.50, 0.75, 1.00
    cube.mips.resize(cube.mipLevels);

    u32 totalBytes = 0;
    for (u32 mip = 0; mip < cube.mipLevels; ++mip) {
        const u32 sz = std::max(1u, baseSize >> mip);
        const u32 faceBytes = sz * sz * 8u; // RGBA16F = 4 * 2 bytes
        cube.mips[mip] = {sz, totalBytes, faceBytes};
        totalBytes += faceBytes * 6u;
    }
    cube.bytes.resize(totalBytes);

    for (u32 mip = 0; mip < cube.mipLevels; ++mip) {
        const u32 sz = cube.mips[mip].size;
        const f32 roughness = static_cast<f32>(mip) / static_cast<f32>(cube.mipLevels - 1);
        const u32 sampleCount = (mip == 0) ? 4u : ((mip == 1) ? 24u : 32u);

        for (u32 face = 0; face < 6; ++face) {
            u16* dst = reinterpret_cast<u16*>(
                cube.bytes.data() + cube.mips[mip].byteOffset + face * cube.mips[mip].faceByteSize);

            for (u32 y = 0; y < sz; ++y) {
                const f32 v = ((static_cast<f32>(y) + 0.5f) / static_cast<f32>(sz)) * 2.0f - 1.0f;
                for (u32 x = 0; x < sz; ++x) {
                    const f32 u = ((static_cast<f32>(x) + 0.5f) / static_cast<f32>(sz)) * 2.0f - 1.0f;
                    const glm::vec3 N = cubemapFaceDir(face, u, v);

                    glm::vec3 prefiltered(0.0f);
                    if (mip == 0) {
                        prefiltered = evalTacticalUrbanEnv(N);
                    } else {
                        const glm::vec3 R = N;
                        const glm::vec3 V = R;
                        f32 totalWeight = 0.0f;
                        for (u32 s = 0; s < sampleCount; ++s) {
                            const glm::vec2 xi(static_cast<f32>(s) / static_cast<f32>(sampleCount),
                                               radicalInverseVdC(s));
                            const glm::vec3 H = importanceSampleGGX(xi, N, roughness);
                            const glm::vec3 L = glm::normalize(2.0f * glm::dot(V, H) * H - V);
                            const f32 NdotL = std::max(glm::dot(N, L), 0.0f);
                            if (NdotL > 0.0f) {
                                prefiltered += evalTacticalUrbanEnv(L) * NdotL;
                                totalWeight += NdotL;
                            }
                        }
                        prefiltered = (totalWeight > 1e-4f) ? (prefiltered / totalWeight) : evalTacticalUrbanEnv(N);
                    }

                    const size_t idx = (static_cast<size_t>(y) * sz + x) * 4u;
                    dst[idx + 0] = floatToHalf(prefiltered.r);
                    dst[idx + 1] = floatToHalf(prefiltered.g);
                    dst[idx + 2] = floatToHalf(prefiltered.b);
                    dst[idx + 3] = floatToHalf(1.0f);
                }
            }
        }
    }
    return cube;
}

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
    const bool isSrgb = (image.format == TextureFormat::R8G8B8A8_SRGB);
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
                if (isSrgb) {
                    for (int c = 0; c < 3; ++c) {
                        const f32 avgLin = 0.25f * (srgbByteToLinear(p00[c]) + srgbByteToLinear(p10[c]) +
                                                    srgbByteToLinear(p01[c]) + srgbByteToLinear(p11[c]));
                        out[c] = linearToSrgbByte(avgLin);
                    }
                    out[3] = static_cast<u8>((static_cast<u32>(p00[3]) + p10[3] + p01[3] + p11[3] + 2u) >> 2);
                } else {
                    for (int c = 0; c < 4; ++c) {
                        out[c] = static_cast<u8>((static_cast<u32>(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                    }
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
            const u32 panelId = hash2D(x / 128, y / 64);
            const i32 panelTint = static_cast<i32>(panelId % 14u) - 7;
            const u32 n0 = hash2D(x, y) & 0xFFu;
            const u32 n1 = hash2D(x >> 2, y >> 2) & 0xFFu;
            const u32 n2 = hash2D(x >> 4, y >> 4) & 0xFFu;
            const u32 lx = x % 128;
            const u32 ly = y % 64;
            const bool seam = (lx < 2) || (ly < 2);
            const bool bevel = (lx == 2 || ly == 2);
            // Architectural formwork tie-rod dimples
            const i32 dx1 = static_cast<i32>(lx) - 24;
            const i32 dx2 = static_cast<i32>(lx) - 104;
            const i32 dy = static_cast<i32>(ly) - 32;
            const bool tieHole = (dx1 * dx1 + dy * dy <= 9) || (dx2 * dx2 + dy * dy <= 9);

            // Subtle vertical rain-streak weathering
            const i32 streak = static_cast<i32>(hash2D(x >> 1, y >> 5) % 14u) - 7;

            i32 val = 128 + panelTint + static_cast<i32>(n0 % 18) + static_cast<i32>(n1 % 16) +
                      static_cast<i32>(n2 % 14) - 24 + streak;
            if (seam) {
                val -= 34;
            } else if (bevel) {
                val += 10;
            }
            if (tieHole) {
                val -= 30;
            }
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = clampU8(val + 3); // Slightly warm sandstone-concrete hue
            img.pixels[idx + 1] = clampU8(val);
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
        const u32 lx = x % 128;
        const u32 ly = y % 64;
        const f32 fine = static_cast<f32>(hash2D(x, y) & 0xFFu) / 255.0f;
        const f32 med = static_cast<f32>(hash2D(x >> 2, y >> 2) & 0xFFu) / 255.0f;
        const bool seam = (lx < 2) || (ly < 2);
        const i32 dx1 = static_cast<i32>(lx) - 24;
        const i32 dx2 = static_cast<i32>(lx) - 104;
        const i32 dy = static_cast<i32>(ly) - 32;
        const bool tieHole = (dx1 * dx1 + dy * dy <= 9) || (dx2 * dx2 + dy * dy <= 9);
        return fine * 0.22f + med * 0.14f - (seam ? 0.55f : 0.0f) - (tieHole ? 0.35f : 0.0f);
    };

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const f32 dx = heightAt(x + 1, y) - heightAt((x + size - 1) % size, y);
            const f32 dy = heightAt(x, y + 1) - heightAt(x, (y + size - 1) % size);
            f32 nx = -dx * 1.6f;
            f32 ny = -dy * 1.6f;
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
            const i32 patch = static_cast<i32>(hash2D(x >> 4, y >> 4) & 31u) - 16;
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = 255;
            img.pixels[idx + 1] = clampU8(static_cast<i32>(roughness) + jitter + patch / 2);
            img.pixels[idx + 2] = metallic;
            img.pixels[idx + 3] = 255;
        }
    }
    generateRgba8Mips(img);
    return img;
}

ImageData TextureLoader::makeGridFloorAlbedo(u32 size) {
    // Weathered tactical urban asphalt & concrete courtyard slabs (replaces dev yellow grid)
    ImageData img;
    img.width = size;
    img.height = size;
    img.format = TextureFormat::R8G8B8A8_SRGB;
    img.pixels.resize(size * size * 4);

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const bool expansionJoint = (x < 2 || y < 2);
            const bool subSeam = ((x % 128) < 2 || (y % 128) < 2);
            const i32 grit = static_cast<i32>(hash2D(x, y) % 24u) - 12;
            const i32 patch = static_cast<i32>(hash2D(x >> 3, y >> 3) % 18u) - 9;
            const i32 aggregate = ((hash2D(x * 3, y * 5) & 31u) == 0u) ? 18 : 0;

            i32 r = 74 + grit + patch + aggregate;
            i32 g = 75 + grit + patch + aggregate;
            i32 b = 77 + grit + patch + aggregate;

            if (expansionJoint) {
                r -= 24;
                g -= 24;
                b -= 22;
            } else if (subSeam) {
                r -= 12;
                g -= 12;
                b -= 11;
            } else if (x >= 120 && x <= 125 && (y % 64) < 34) {
                // Faded weathered urban road dash paint
                const i32 wear = static_cast<i32>(hash2D(x, y) % 40u);
                r = (r * 35 + (168 - wear) * 65) / 100;
                g = (g * 35 + (146 - wear) * 65) / 100;
                b = (b * 35 + (92 - wear / 2) * 65) / 100;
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
            i32 r = (border ? 76 : (rib ? 60 : 82)) + noise;
            i32 g = (border ? 82 : (rib ? 66 : 88)) + noise;
            i32 b = (border ? 72 : (rib ? 58 : 74)) + noise;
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
            img.pixels[idx + 1] = clampU8((border ? 110 : 138) + jitter);
            img.pixels[idx + 2] = border ? 220 : 185;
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
    // CRITICAL FIX: Linear UNORM format so linear indirect radiance isn't crushed 5x by hardware sRGB decode!
    img.format = TextureFormat::R8G8B8A8_UNORM;
    img.pixels.resize(size * size * 4);

    // World-mapped [-30..+30] top-down indirect sky/sun bounce + tower/pillar/wall contact AO
    for (u32 y = 0; y < size; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(size - 1);
        const f32 wz = (v - 0.5f) * 60.0f;
        for (u32 x = 0; x < size; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(size - 1);
            const f32 wx = (u - 0.5f) * 60.0f;

            // Balanced linear sky + warm ground bounce baseline
            f32 r = 0.24f;
            f32 g = 0.27f;
            f32 b = 0.33f;
            f32 ao = 1.0f;

            // Warm tactical floodlights near mid-lane towers & central cover
            const f32 d1 = std::sqrt((wx + 10.0f) * (wx + 10.0f) + (wz + 12.0f) * (wz + 12.0f));
            const f32 d2 = std::sqrt((wx - 10.0f) * (wx - 10.0f) + (wz + 12.0f) * (wz + 12.0f));
            const f32 d3 = std::sqrt(wx * wx + (wz - 4.0f) * (wz - 4.0f));
            const f32 warm = std::exp(-d1 * 0.11f) * 0.38f +
                             std::exp(-d2 * 0.11f) * 0.38f +
                             std::exp(-d3 * 0.14f) * 0.24f;
            r += warm * 0.55f;
            g += warm * 0.38f;
            b += warm * 0.18f;

            // Contact AO near perimeter walls (+/-27m)
            const f32 wallEdge = std::max(std::abs(wx), std::abs(wz));
            if (wallEdge > 23.0f) {
                ao *= std::clamp(1.0f - (wallEdge - 23.0f) * 0.11f, 0.42f, 1.0f);
            }

            // Baked contact AO rings around the 4 concrete towers (+/-14, -14) and (+/-15, +12)
            const f32 towerCenters[4][2] = {{-14.0f, -14.0f}, {14.0f, -14.0f}, {-15.0f, 12.0f}, {15.0f, 12.0f}};
            for (const auto& tc : towerCenters) {
                const f32 dx = std::max(0.0f, std::abs(wx - tc[0]) - 4.5f);
                const f32 dz = std::max(0.0f, std::abs(wz - tc[1]) - 4.5f);
                const f32 dist = std::sqrt(dx * dx + dz * dz);
                if (dist < 2.8f) {
                    ao *= glm::mix(0.46f, 1.0f, dist / 2.8f);
                }
            }

            // Baked contact AO around mid-lane colonnade pillars (+/-6.5, i*7.5)
            for (int i = -2; i <= 2; ++i) {
                const f32 pz = static_cast<f32>(i) * 7.5f;
                for (f32 px : {-6.5f, 6.5f}) {
                    const f32 dist = std::sqrt((wx - px) * (wx - px) + (wz - pz) * (wz - pz));
                    if (dist < 1.8f) {
                        ao *= glm::mix(0.55f, 1.0f, std::clamp((dist - 0.55f) / 1.25f, 0.0f, 1.0f));
                    }
                }
            }

            // Under central catwalk shadow (z around -14, |x| < 6)
            if (std::abs(wx) < 6.8f && std::abs(wz + 14.0f) < 3.2f) {
                ao *= 0.48f;
                r *= 0.68f;
                g *= 0.72f;
                b *= 0.82f;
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
