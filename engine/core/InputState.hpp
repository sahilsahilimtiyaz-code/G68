#pragma once

#include "engine/core/Types.hpp"

namespace g68 {

struct InputState {
    // Normalized movement axes [-1, 1]
    f32 moveX = 0.0f; // Strafe right (+), left (-)
    f32 moveY = 0.0f; // Forward (+), backward (-)

    // Look delta in radians (accumulated per frame and consumed)
    f32 lookDeltaX = 0.0f; // Yaw
    f32 lookDeltaY = 0.0f; // Pitch

    bool sprint = false;
    bool crouchOrSlide = false;
    bool jumpPressed = false;
    bool adsHeld = false;
    bool fireHeld = false;
    bool fireJustPressed = false;
    bool reloadPressed = false;
    bool reloadHeld = false;
    bool qualityHeld = false;

    // Cycle quality profile debug trigger
    bool cycleQualityPressed = false;

    // Logical screen dimensions (in pixels, post-orientation) for touch HUD
    f32 screenWidth = 1280.0f;
    f32 screenHeight = 720.0f;

    // Touch feedback coordinates (for HUD visualization on Android)
    bool leftStickActive = false;
    f32 leftStickOriginX = 0.0f;
    f32 leftStickOriginY = 0.0f;
    f32 leftStickCurrX = 0.0f;
    f32 leftStickCurrY = 0.0f;
};

} // namespace g68
