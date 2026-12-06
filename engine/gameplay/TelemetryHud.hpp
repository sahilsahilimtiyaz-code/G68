#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/InputState.hpp"
#include "engine/core/LinearArena.hpp"
#include <glm/glm.hpp>
#include <vector>

namespace g68 {

struct HudVertex {
    glm::vec2 posPx;
    glm::vec2 uv;
    glm::vec4 color;
};

struct HudRect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;

    constexpr bool contains(f32 px, f32 py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

struct HudLayout {
    f32 screenWidth = 1280.0f;
    f32 screenHeight = 720.0f;
    f32 uiScale = 1.0f;
    f32 textScale = 1.6f;
    f32 margin = 24.0f;
    HudRect telemetryPanel{};
    HudRect fireBtn{};
    HudRect adsBtn{};
    HudRect slideBtn{};
    HudRect reloadBtn{};
    HudRect qualityBtn{};
};

struct TelemetrySnapshot {
    f32 fps = 0.0f;
    f32 frameTimeMs = 0.0f;
    u32 drawCalls = 0;
    u32 culledObjects = 0;
    u32 totalObjects = 0;
    f32 resolutionScale = 1.0f;
    const char* qualityName = "Ultra_Flagship_120FPS";
    const char* gpuName = "Unknown GPU";
    u32 physicsBodies = 0;
    f32 lastHitDist = 0.0f;
    const char* audioStatus = "OFF";
    const char* mapName = "PROCEDURAL_URBAN";
    const char* weaponName = "PROCEDURAL_CARBINE";
    u32 magAmmo = 30;
    u32 reserveAmmo = 120;
    f32 reloadProgress = 0.0f;
    bool reloading = false;
    f32 fireFlash = 0.0f;
    f32 reloadFlash = 0.0f;
    f32 qualityFlash = 0.0f;
    f32 adsBlend = 0.0f;
    bool astcActive = false;
    bool isAndroid = false;
};

class TelemetryHud {
public:
    static constexpr u32 kAtlasWidth = 128;
    static constexpr u32 kAtlasHeight = 64;
    static constexpr size_t kMaxQuads = 2048;

    // Single source of truth for HUD panel and virtual touch button rects in logical coordinates
    static HudLayout computeLayout(f32 width, f32 height) noexcept;

    void init();

    // Generates a 128x64 R8_UNORM bitmap font atlas (ASCII 32..126, 8x8 cells).
    std::vector<u8> buildFontAtlasPixels() const;

    // Builds quads & indices for the current frame with zero heap allocations.
    void buildFrame(const TelemetrySnapshot& stats, const InputState& input) noexcept;

    const HudVertex* vertices() const noexcept { return m_vertices.data(); }
    u32 vertexCount() const noexcept { return static_cast<u32>(m_vertices.size()); }
    const u16* indices() const noexcept { return m_indices.data(); }
    u32 indexCount() const noexcept { return static_cast<u32>(m_indices.size()); }

private:
    void pushSolidRect(f32 x, f32 y, f32 w, f32 h, glm::vec4 color) noexcept;
    void pushRectOutline(f32 x, f32 y, f32 w, f32 h, f32 thickness, glm::vec4 color) noexcept;
    void pushText(f32 x, f32 y, f32 scale, glm::vec4 color, const char* text) noexcept;

    FixedFrameBuffer<HudVertex> m_vertices;
    FixedFrameBuffer<u16> m_indices;
};

} // namespace g68
