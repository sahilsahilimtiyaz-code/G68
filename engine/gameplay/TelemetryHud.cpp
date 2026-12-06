#include "engine/gameplay/TelemetryHud.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace g68 {

namespace {

// Compact 5x7 font bitmaps (5 columns per glyph, LSB = top row) for ASCII 32..95 (uppercase/digits/symbols)
struct Glyph5x7 {
    u8 cols[5];
};

constexpr Glyph5x7 kFontTable[64] = {
    {{0x00,0x00,0x00,0x00,0x00}}, // ' ' (32)
    {{0x00,0x00,0x5F,0x00,0x00}}, // '!'
    {{0x00,0x07,0x00,0x07,0x00}}, // '"'
    {{0x14,0x7F,0x14,0x7F,0x14}}, // '#'
    {{0x24,0x2A,0x7F,0x2A,0x12}}, // '$'
    {{0x23,0x13,0x08,0x64,0x62}}, // '%'
    {{0x36,0x49,0x55,0x22,0x50}}, // '&'
    {{0x00,0x05,0x03,0x00,0x00}}, // '\''
    {{0x00,0x1C,0x22,0x41,0x00}}, // '('
    {{0x00,0x41,0x22,0x1C,0x00}}, // ')'
    {{0x14,0x08,0x3E,0x08,0x14}}, // '*'
    {{0x08,0x08,0x3E,0x08,0x08}}, // '+'
    {{0x00,0x50,0x30,0x00,0x00}}, // ','
    {{0x08,0x08,0x08,0x08,0x08}}, // '-'
    {{0x00,0x60,0x60,0x00,0x00}}, // '.'
    {{0x20,0x10,0x08,0x04,0x02}}, // '/'
    {{0x3E,0x51,0x49,0x45,0x3E}}, // '0'
    {{0x00,0x42,0x7F,0x40,0x00}}, // '1'
    {{0x42,0x61,0x51,0x49,0x46}}, // '2'
    {{0x21,0x41,0x45,0x4B,0x31}}, // '3'
    {{0x18,0x14,0x12,0x7F,0x10}}, // '4'
    {{0x27,0x45,0x45,0x45,0x39}}, // '5'
    {{0x3C,0x4A,0x49,0x49,0x30}}, // '6'
    {{0x01,0x71,0x09,0x05,0x03}}, // '7'
    {{0x36,0x49,0x49,0x49,0x36}}, // '8'
    {{0x06,0x49,0x49,0x29,0x1E}}, // '9'
    {{0x00,0x36,0x36,0x00,0x00}}, // ':'
    {{0x00,0x56,0x36,0x00,0x00}}, // ';'
    {{0x08,0x14,0x22,0x41,0x00}}, // '<'
    {{0x14,0x14,0x14,0x14,0x14}}, // '='
    {{0x00,0x41,0x22,0x14,0x08}}, // '>'
    {{0x02,0x01,0x51,0x09,0x06}}, // '?'
    {{0x32,0x49,0x79,0x41,0x3E}}, // '@'
    {{0x7E,0x11,0x11,0x11,0x7E}}, // 'A'
    {{0x7F,0x49,0x49,0x49,0x36}}, // 'B'
    {{0x3E,0x41,0x41,0x41,0x22}}, // 'C'
    {{0x7F,0x41,0x41,0x22,0x1C}}, // 'D'
    {{0x7F,0x49,0x49,0x49,0x41}}, // 'E'
    {{0x7F,0x09,0x09,0x09,0x01}}, // 'F'
    {{0x3E,0x41,0x49,0x49,0x7A}}, // 'G'
    {{0x7F,0x08,0x08,0x08,0x7F}}, // 'H'
    {{0x00,0x41,0x7F,0x41,0x00}}, // 'I'
    {{0x20,0x40,0x41,0x3F,0x01}}, // 'J'
    {{0x7F,0x08,0x14,0x22,0x41}}, // 'K'
    {{0x7F,0x40,0x40,0x40,0x40}}, // 'L'
    {{0x7F,0x02,0x0C,0x02,0x7F}}, // 'M'
    {{0x7F,0x04,0x08,0x10,0x7F}}, // 'N'
    {{0x3E,0x41,0x41,0x41,0x3E}}, // 'O'
    {{0x7F,0x09,0x09,0x09,0x06}}, // 'P'
    {{0x3E,0x41,0x51,0x21,0x5E}}, // 'Q'
    {{0x7F,0x09,0x19,0x29,0x46}}, // 'R'
    {{0x46,0x49,0x49,0x49,0x31}}, // 'S'
    {{0x01,0x01,0x7F,0x01,0x01}}, // 'T'
    {{0x3F,0x40,0x40,0x40,0x3F}}, // 'U'
    {{0x1F,0x20,0x40,0x20,0x1F}}, // 'V'
    {{0x3F,0x40,0x38,0x40,0x3F}}, // 'W'
    {{0x63,0x14,0x08,0x14,0x63}}, // 'X'
    {{0x07,0x08,0x70,0x08,0x07}}, // 'Y'
    {{0x61,0x51,0x49,0x45,0x43}}, // 'Z'
    {{0x00,0x7F,0x41,0x41,0x00}}, // '['
    {{0x02,0x04,0x08,0x10,0x20}}, // '\'
    {{0x00,0x41,0x41,0x7F,0x00}}, // ']'
    {{0x04,0x02,0x01,0x02,0x04}}, // '^'
    {{0x40,0x40,0x40,0x40,0x40}}, // '_'
};

u32 mapCharIndex(char c) noexcept {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    if (c < 32 || c > 95) {
        return 0;
    }
    return static_cast<u32>(c - 32);
}

} // namespace

void TelemetryHud::init() {
    m_vertices.init(kMaxQuads * 4);
    m_indices.init(kMaxQuads * 6);
}

std::vector<u8> TelemetryHud::buildFontAtlasPixels() const {
    std::vector<u8> pixels(kAtlasWidth * kAtlasHeight, 0);
    // 16 columns x 4 rows of 8x8 cells = 64 glyphs
    for (u32 glyphIdx = 0; glyphIdx < 64; ++glyphIdx) {
        const u32 cellX = (glyphIdx % 16) * 8;
        const u32 cellY = (glyphIdx / 16) * 8;
        const Glyph5x7& g = kFontTable[glyphIdx];
        for (u32 col = 0; col < 5; ++col) {
            for (u32 row = 0; row < 7; ++row) {
                if ((g.cols[col] >> row) & 1u) {
                    pixels[(cellY + row) * kAtlasWidth + (cellX + col)] = 255;
                }
            }
        }
    }
    return pixels;
}

void TelemetryHud::pushSolidRect(f32 x, f32 y, f32 w, f32 h, glm::vec4 color) noexcept {
    if (m_vertices.size() + 4 > m_vertices.capacity() || m_indices.size() + 6 > m_indices.capacity()) {
        return;
    }
    const u16 base = static_cast<u16>(m_vertices.size());
    const glm::vec2 noTex(-1.0f, -1.0f);
    m_vertices.push_back({{x, y}, noTex, color});
    m_vertices.push_back({{x + w, y}, noTex, color});
    m_vertices.push_back({{x + w, y + h}, noTex, color});
    m_vertices.push_back({{x, y + h}, noTex, color});

    m_indices.push_back(base + 0);
    m_indices.push_back(base + 1);
    m_indices.push_back(base + 2);
    m_indices.push_back(base + 0);
    m_indices.push_back(base + 2);
    m_indices.push_back(base + 3);
}

void TelemetryHud::pushRectOutline(f32 x, f32 y, f32 w, f32 h, f32 thickness, glm::vec4 color) noexcept {
    pushSolidRect(x, y, w, thickness, color);
    pushSolidRect(x, y + h - thickness, w, thickness, color);
    pushSolidRect(x, y + thickness, thickness, h - 2.0f * thickness, color);
    pushSolidRect(x + w - thickness, y + thickness, thickness, h - 2.0f * thickness, color);
}

void TelemetryHud::pushText(f32 x, f32 y, f32 scale, glm::vec4 color, const char* text) noexcept {
    if (!text) {
        return;
    }
    f32 cursorX = x;
    const f32 charW = 5.0f * scale;
    const f32 charH = 7.0f * scale;
    const f32 advance = 6.0f * scale;

    for (const char* p = text; *p != '\0'; ++p) {
        if (*p == '\n') {
            cursorX = x;
            y += 9.0f * scale;
            continue;
        }
        const u32 idx = mapCharIndex(*p);
        if (idx != 0) {
            if (m_vertices.size() + 4 > m_vertices.capacity() || m_indices.size() + 6 > m_indices.capacity()) {
                return;
            }
            const f32 u0 = static_cast<f32>((idx % 16) * 8) / static_cast<f32>(kAtlasWidth);
            const f32 v0 = static_cast<f32>((idx / 16) * 8) / static_cast<f32>(kAtlasHeight);
            const f32 u1 = u0 + 5.0f / static_cast<f32>(kAtlasWidth);
            const f32 v1 = v0 + 7.0f / static_cast<f32>(kAtlasHeight);

            const u16 base = static_cast<u16>(m_vertices.size());
            m_vertices.push_back({{cursorX, y}, {u0, v0}, color});
            m_vertices.push_back({{cursorX + charW, y}, {u1, v0}, color});
            m_vertices.push_back({{cursorX + charW, y + charH}, {u1, v1}, color});
            m_vertices.push_back({{cursorX, y + charH}, {u0, v1}, color});

            m_indices.push_back(base + 0);
            m_indices.push_back(base + 1);
            m_indices.push_back(base + 2);
            m_indices.push_back(base + 0);
            m_indices.push_back(base + 2);
            m_indices.push_back(base + 3);
        }
        cursorX += advance;
    }
}

HudLayout TelemetryHud::computeLayout(f32 width, f32 height) noexcept {
    HudLayout L;
    L.screenWidth = std::max(width, 1.0f);
    L.screenHeight = std::max(height, 1.0f);
    L.uiScale = std::clamp(L.screenHeight / 720.0f, 0.85f, 2.0f);
    L.textScale = 1.65f * L.uiScale;
    L.margin = 20.0f * L.uiScale;

    // Top-right QUALITY button positioned cleanly outside telemetry panel
    const f32 qW = 152.0f * L.uiScale;
    const f32 qH = 48.0f * L.uiScale;
    L.qualityBtn = {L.screenWidth - L.margin - qW, L.margin, qW, qH};

    // Telemetry backdrop panel capped below 70% width and strictly left of QUALITY button
    const f32 pad = 14.0f * L.uiScale;
    const f32 maxPanelRight = std::min(L.screenWidth * 0.68f, L.qualityBtn.x - L.margin * 1.25f);
    const f32 boxW = std::clamp(510.0f * L.uiScale, 220.0f * L.uiScale, std::max(220.0f * L.uiScale, maxPanelRight - pad));
    const f32 boxH = 148.0f * L.uiScale;
    L.telemetryPanel = {pad, pad, boxW, boxH};

    // Bottom-right 2x2 combat buttons
    const f32 btnSize = 94.0f * L.uiScale;
    const f32 btnGap = 18.0f * L.uiScale;
    L.fireBtn = {L.screenWidth - L.margin - btnSize, L.screenHeight - L.margin - btnSize, btnSize, btnSize};
    L.adsBtn = {L.fireBtn.x - btnSize - btnGap, L.fireBtn.y, btnSize, btnSize};
    L.slideBtn = {L.fireBtn.x, L.fireBtn.y - btnSize - btnGap, btnSize, btnSize};
    L.reloadBtn = {L.adsBtn.x, L.slideBtn.y, btnSize, btnSize};

    return L;
}

void TelemetryHud::buildFrame(const TelemetrySnapshot& stats, const InputState& input) noexcept {
    m_vertices.clear();
    m_indices.clear();

    const HudLayout L = computeLayout(input.screenWidth, input.screenHeight);
    const f32 W = L.screenWidth;
    const f32 H = L.screenHeight;
    const f32 uiScale = L.uiScale;
    const f32 textScale = L.textScale;

    // Telemetry backdrop panel (top-left)
    const HudRect& box = L.telemetryPanel;
    pushSolidRect(box.x, box.y, box.w, box.h, {0.03f, 0.05f, 0.08f, 0.72f});
    pushRectOutline(box.x, box.y, box.w, box.h, 1.5f * uiScale, {0.25f, 0.72f, 0.92f, 0.65f});

    // Shrink text proportionally only if box was clamped on a very narrow window
    const f32 fitScale = std::min(1.0f, (box.w - 20.0f * uiScale) / (46.0f * 6.0f * textScale));
    const f32 tScale = textScale * fitScale;
    const f32 tx = box.x + 12.0f * uiScale;
    const f32 rowStep = 20.0f * uiScale;

    char lineBuf[128];
    std::snprintf(lineBuf, sizeof(lineBuf), "FPS: %.1f  (%.2f MS)", stats.fps, stats.frameTimeMs);
    pushText(tx, box.y + 9.0f * uiScale, tScale, {0.35f, 0.96f, 0.55f, 1.0f}, lineBuf);

    std::snprintf(lineBuf, sizeof(lineBuf), "DRAWS: %u  CULLED: %u/%u  ASTC: %s",
                  stats.drawCalls, stats.culledObjects, stats.totalObjects, stats.astcActive ? "ON" : "FALLBACK");
    pushText(tx, box.y + 9.0f * uiScale + rowStep * 1.0f, tScale, {0.92f, 0.94f, 0.98f, 1.0f}, lineBuf);

    std::snprintf(lineBuf, sizeof(lineBuf), "SCALE: %d%%  [%s]",
                  static_cast<int>(stats.resolutionScale * 100.0f + 0.5f), stats.qualityName);
    pushText(tx, box.y + 9.0f * uiScale + rowStep * 2.0f, tScale, {0.96f, 0.80f, 0.35f, 1.0f}, lineBuf);

    std::snprintf(lineBuf, sizeof(lineBuf), "JOLT BODIES: %u  HIT: %.1FM  AUDIO: %s",
                  stats.physicsBodies, stats.lastHitDist, stats.audioStatus ? stats.audioStatus : "OFF");
    pushText(tx, box.y + 9.0f * uiScale + rowStep * 3.0f, tScale * 0.92f, {0.65f, 0.95f, 0.88f, 1.0f}, lineBuf);

    std::snprintf(lineBuf, sizeof(lineBuf), "MAP: %.18s  WPN: %.18s",
                  stats.mapName ? stats.mapName : "?", stats.weaponName ? stats.weaponName : "?");
    pushText(tx, box.y + 9.0f * uiScale + rowStep * 4.0f, tScale * 0.90f, {0.90f, 0.92f, 0.98f, 1.0f}, lineBuf);

    std::snprintf(lineBuf, sizeof(lineBuf), "GPU: %.38s", stats.gpuName ? stats.gpuName : "UNKNOWN");
    pushText(tx, box.y + 9.0f * uiScale + rowStep * 5.0f, tScale * 0.88f, {0.72f, 0.84f, 0.96f, 1.0f}, lineBuf);

    pushText(tx, box.y + 9.0f * uiScale + rowStep * 6.0f, tScale * 0.82f, {0.62f, 0.68f, 0.76f, 1.0f},
             stats.isAndroid ? "TAP QUALITY/RELOAD | HOLD FIRE FULL AUTO" : "WASD/MOUSE | SHIFT/CTRL/LMB/RMB | R=RELOAD | Q=QUAL");

    // Center tactical hip-fire crosshair (fades smoothly into the 3D holographic red dot in ADS)
    const f32 cx = W * 0.5f;
    const f32 cy = H * 0.5f;
    const f32 hipAlpha = std::clamp(1.0f - stats.adsBlend * 1.45f, 0.0f, 1.0f);
    if (hipAlpha > 0.02f) {
        const f32 gap = (7.5f + stats.fireFlash * 5.0f) * uiScale;
        const f32 arm = 9.5f * uiScale;
        const f32 thick = 2.0f * uiScale;
        const glm::vec4 crossCol(0.95f, 0.98f, 1.0f, 0.86f * hipAlpha);
        pushSolidRect(cx - gap - arm, cy - thick * 0.5f, arm, thick, crossCol);
        pushSolidRect(cx + gap, cy - thick * 0.5f, arm, thick, crossCol);
        pushSolidRect(cx - thick * 0.5f, cy - gap - arm, thick, arm, crossCol);
        pushSolidRect(cx - thick * 0.5f, cy + gap, thick, arm, crossCol);
        pushSolidRect(cx - thick * 0.5f, cy - thick * 0.5f, thick, thick, {0.96f, 0.98f, 1.0f, 0.72f * hipAlpha});
    }

    // Reload progress bar directly beneath crosshair when reloading
    if (stats.reloading) {
        const f32 barW = 148.0f * uiScale;
        const f32 barH = 10.0f * uiScale;
        const f32 bx = cx - barW * 0.5f;
        const f32 by = cy + 36.0f * uiScale;
        pushSolidRect(bx, by, barW, barH, {0.04f, 0.06f, 0.10f, 0.78f});
        pushSolidRect(bx + 2.0f * uiScale, by + 2.0f * uiScale,
                      std::max(0.0f, (barW - 4.0f * uiScale) * std::clamp(stats.reloadProgress, 0.0f, 1.0f)),
                      barH - 4.0f * uiScale, {0.98f, 0.76f, 0.24f, 0.96f});
        pushRectOutline(bx, by, barW, barH, 1.5f * uiScale, {0.92f, 0.94f, 0.98f, 0.75f});
        pushText(cx - 42.0f * uiScale, by + barH + 5.0f * uiScale, tScale * 0.8f, {1.0f, 0.90f, 0.55f, 0.98f}, "RELOADING");
    }

    // Bottom-center Ammo HUD widget (AMMO: 30 / 120)
    {
        char ammoBuf[48];
        std::snprintf(ammoBuf, sizeof(ammoBuf), "AMMO: %02u / %u", stats.magAmmo, stats.reserveAmmo);
        const f32 aScale = tScale * 1.15f;
        const f32 aTextW = (static_cast<f32>(std::strlen(ammoBuf)) * 6.0f - 1.0f) * aScale;
        const f32 abW = aTextW + 28.0f * uiScale;
        const f32 abH = 34.0f * uiScale;
        const f32 abX = cx - abW * 0.5f;
        const f32 abY = H - L.margin - abH;
        const glm::vec4 ammoCol = (stats.magAmmo <= 6)
            ? glm::vec4(1.0f, 0.34f, 0.24f, 1.0f)
            : glm::vec4(0.95f, 0.97f, 1.0f, 1.0f);
        pushSolidRect(abX, abY, abW, abH, {0.03f, 0.05f, 0.08f, 0.72f});
        pushRectOutline(abX, abY, abW, abH, 1.5f * uiScale, {0.40f, 0.80f, 0.96f, 0.65f});
        pushText(abX + 14.0f * uiScale, abY + 10.0f * uiScale, aScale, ammoCol, ammoBuf);
    }

    // Android multi-touch virtual controls overlay
    if (stats.isAndroid) {
        auto drawButton = [&](const HudRect& r, const char* label, glm::vec3 accent, bool active, f32 flash) {
            const f32 highlight = active ? 1.0f : std::clamp(flash, 0.0f, 1.0f);
            const glm::vec4 fillColor = glm::mix(
                glm::vec4(0.10f, 0.13f, 0.18f, 0.48f),
                glm::vec4(accent.r, accent.g, accent.b, 0.82f),
                highlight);
            const glm::vec4 borderColor = glm::mix(
                glm::vec4(accent.r, accent.g, accent.b, 0.85f),
                glm::vec4(1.0f, 1.0f, 1.0f, 1.0f),
                highlight * 0.65f);
            const f32 borderThick = glm::mix(2.0f, 3.6f, highlight) * uiScale;

            pushSolidRect(r.x, r.y, r.w, r.h, fillColor);
            pushRectOutline(r.x, r.y, r.w, r.h, borderThick, borderColor);

            const f32 labelScale = tScale * 0.92f;
            const f32 labelLen = static_cast<f32>(std::strlen(label));
            const f32 textW = (labelLen * 6.0f - 1.0f) * labelScale;
            const f32 textH = 7.0f * labelScale;
            const f32 lx = r.x + (r.w - textW) * 0.5f;
            const f32 ly = r.y + (r.h - textH) * 0.5f;
            pushText(lx, ly, labelScale, {1.0f, 1.0f, 1.0f, 0.98f}, label);
        };

        drawButton(L.fireBtn,    "FIRE",    {0.96f, 0.28f, 0.18f}, input.fireHeld,       stats.fireFlash);
        drawButton(L.adsBtn,     "ADS",     {0.28f, 0.72f, 1.00f}, input.adsHeld,        0.0f);
        drawButton(L.slideBtn,   "SLIDE",   {0.96f, 0.75f, 0.22f}, input.crouchOrSlide,  0.0f);
        drawButton(L.reloadBtn,  "RELOAD",  {0.34f, 0.92f, 0.52f}, input.reloadHeld,     stats.reloadFlash);
        drawButton(L.qualityBtn, "QUALITY", {0.35f, 0.88f, 0.96f}, input.qualityHeld,    stats.qualityFlash);

        // Left virtual joystick indicator
        const f32 stickBaseX = input.leftStickActive ? input.leftStickOriginX : (L.margin + 95.0f * uiScale);
        const f32 stickBaseY = input.leftStickActive ? input.leftStickOriginY : (H - L.margin - 95.0f * uiScale);
        const f32 outerR = 72.0f * uiScale;
        pushRectOutline(stickBaseX - outerR, stickBaseY - outerR, outerR * 2.0f, outerR * 2.0f, 2.0f * uiScale, {0.8f, 0.88f, 0.96f, 0.38f});
        const f32 knobX = input.leftStickActive ? input.leftStickCurrX : stickBaseX;
        const f32 knobY = input.leftStickActive ? input.leftStickCurrY : stickBaseY;
        const f32 knobR = 24.0f * uiScale;
        pushSolidRect(knobX - knobR, knobY - knobR, knobR * 2.0f, knobR * 2.0f, {0.85f, 0.92f, 1.0f, 0.45f});
    }
}

} // namespace g68
