#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/InputState.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include <glm/glm.hpp>

namespace g68 {

class FpsController {
public:
    void reset(glm::vec3 spawnPos = {0.0f, 0.0f, 11.5f}, f32 yawRadians = 0.0f) noexcept;
    void update(f32 dt, const InputState& input, PhysicsWorld& physics) noexcept;

    void addCameraKick(f32 pitchRad, f32 yawRad, f32 rollRad) noexcept;
    void notifyWeaponFired() noexcept { m_fireShakeTimer = 0.09f; }

    glm::vec3 eyePosition() const noexcept;
    glm::vec3 forwardDir() const noexcept;
    glm::vec3 rightDir() const noexcept;
    glm::mat4 viewMatrix() const noexcept;
    f32 currentFovDegrees() const noexcept { return m_currentFovDeg; }
    f32 speedNormalized() const noexcept;
    bool isSliding() const noexcept { return m_slideTimer > 0.0f; }
    bool isSprinting() const noexcept { return m_sprinting; }
    bool isCrouching() const noexcept { return m_crouching; }
    bool isGrounded() const noexcept { return m_grounded; }
    f32 walkCyclePhase() const noexcept { return m_walkPhase; }

    // Per-frame audio/gameplay event flags
    bool slideJustStarted() const noexcept { return m_slideJustStarted; }
    bool footstepJustTriggered() const noexcept { return m_footstepTriggered; }
    bool adsJustToggled() const noexcept { return m_adsJustToggled; }
    bool landedThisFrame() const noexcept { return m_landedThisFrame; }

private:
    glm::vec3 m_position{0.0f, 0.0f, 11.5f};
    glm::vec3 m_velocity{0.0f, 0.0f, 0.0f};
    glm::vec3 m_desiredHorizVel{0.0f, 0.0f, 0.0f};
    glm::vec3 m_slideVel{0.0f, 0.0f, 0.0f};

    f32 m_yaw = 0.0f;
    f32 m_pitch = 0.0f;
    f32 m_eyeHeight = 1.68f;
    f32 m_currentFovDeg = 75.0f;
    f32 m_walkPhase = 0.0f;
    f32 m_prevStepBucket = 0.0f;
    f32 m_slideTimer = 0.0f;
    f32 m_slideCooldown = 0.0f;
    bool m_crouching = false;
    bool m_sprinting = false;
    bool m_grounded = true;
    bool m_prevGrounded = true;
    bool m_prevCrouchHeld = false;
    bool m_prevAdsHeld = false;
    bool m_slideJustStarted = false;
    bool m_footstepTriggered = false;
    bool m_adsJustToggled = false;
    bool m_landedThisFrame = false;

    glm::vec3 m_camKickAngles{0.0f};
    glm::vec3 m_camKickVel{0.0f};
    f32 m_landingDip = 0.0f;
    f32 m_landingVel = 0.0f;
    f32 m_fireShakeTimer = 0.0f;
    f32 m_totalTime = 0.0f;
};

} // namespace g68
