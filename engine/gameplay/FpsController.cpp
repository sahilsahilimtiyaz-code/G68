#include "engine/gameplay/FpsController.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace g68 {

void FpsController::reset(glm::vec3 spawnPos, f32 yawRadians) noexcept {
    m_position = spawnPos;
    m_velocity = glm::vec3(0.0f);
    m_desiredHorizVel = glm::vec3(0.0f);
    m_slideVel = glm::vec3(0.0f);
    m_yaw = yawRadians;
    m_pitch = 0.0f;
    m_eyeHeight = 1.68f;
    m_currentFovDeg = 75.0f;
    m_walkPhase = 0.0f;
    m_prevStepBucket = 0.0f;
    m_slideTimer = 0.0f;
    m_slideCooldown = 0.0f;
    m_crouching = false;
    m_sprinting = false;
    m_grounded = true;
    m_prevGrounded = true;
    m_prevCrouchHeld = false;
    m_prevAdsHeld = false;
    m_slideJustStarted = false;
    m_footstepTriggered = false;
    m_adsJustToggled = false;
    m_landedThisFrame = false;
    m_camKickAngles = glm::vec3(0.0f);
    m_camKickVel = glm::vec3(0.0f);
    m_landingDip = 0.0f;
    m_landingVel = 0.0f;
    m_fireShakeTimer = 0.0f;
    m_totalTime = 0.0f;
}

void FpsController::addCameraKick(f32 pitchRad, f32 yawRad, f32 rollRad) noexcept {
    m_camKickVel.x += pitchRad;
    m_camKickVel.y += yawRad;
    m_camKickVel.z += rollRad;
}

void FpsController::update(f32 dt, const InputState& input, PhysicsWorld& physics) noexcept {
    dt = std::clamp(dt, 0.0001f, 0.05f);
    m_totalTime += dt;
    m_slideJustStarted = false;
    m_footstepTriggered = false;
    m_landedThisFrame = false;
    m_adsJustToggled = (input.adsHeld != m_prevAdsHeld);
    m_prevAdsHeld = input.adsHeld;
    m_fireShakeTimer = std::max(0.0f, m_fireShakeTimer - dt);

    // Step camera kick & landing dip critically damped springs cleanly
    {
        f32 rem = dt;
        while (rem > 1e-5f) {
            const f32 h = std::min(rem, 0.004f);
            const glm::vec3 force = -190.0f * m_camKickAngles - 26.0f * m_camKickVel;
            m_camKickVel += force * h;
            m_camKickAngles += m_camKickVel * h;

            const f32 landF = -160.0f * m_landingDip - 22.0f * m_landingVel;
            m_landingVel += landF * h;
            m_landingDip += m_landingVel * h;
            rem -= h;
        }
    }

    m_yaw -= input.lookDeltaX;
    m_pitch = std::clamp(m_pitch - input.lookDeltaY, glm::radians(-85.0f), glm::radians(85.0f));

    const glm::vec3 flatForward(-std::sin(m_yaw), 0.0f, -std::cos(m_yaw));
    const glm::vec3 flatRight(std::cos(m_yaw), 0.0f, -std::sin(m_yaw));

    glm::vec2 moveInput(input.moveX, input.moveY);
    const f32 inputLen = glm::length(moveInput);
    if (inputLen > 1.0f) {
        moveInput /= inputLen;
    }

    const glm::vec3 wishDir = flatRight * moveInput.x + flatForward * moveInput.y;
    const f32 horizSpeed = glm::length(glm::vec2(m_velocity.x, m_velocity.z));

    m_slideCooldown = std::max(0.0f, m_slideCooldown - dt);

    const bool crouchJustPressed = input.crouchOrSlide && !m_prevCrouchHeld;
    m_prevCrouchHeld = input.crouchOrSlide;

    if (crouchJustPressed && m_grounded && horizSpeed > 5.4f && m_slideCooldown <= 0.0f && m_slideTimer <= 0.0f) {
        m_slideTimer = 0.55f;
        m_slideCooldown = 0.85f;
        const glm::vec3 slideDir = (glm::length(wishDir) > 0.05f) ? glm::normalize(wishDir) : flatForward;
        m_slideVel = slideDir * 11.8f;
        m_slideJustStarted = true;
    }

    if (m_slideTimer > 0.0f) {
        m_slideTimer = std::max(0.0f, m_slideTimer - dt);
        m_crouching = true;
        m_sprinting = false;
        const f32 decay = std::exp(-3.2f * dt);
        m_slideVel.x *= decay;
        m_slideVel.z *= decay;
    } else {
        m_crouching = input.crouchOrSlide;
        m_sprinting = input.sprint && !m_crouching && !input.adsHeld && !input.fireHeld && (input.moveY > 0.1f);
        const f32 maxSpeed = m_crouching ? 3.2f : (m_sprinting ? 7.8f : 5.2f);
        const glm::vec3 targetVel = wishDir * maxSpeed;
        const f32 accelRate = m_grounded ? 18.0f : 5.5f;
        const f32 alpha = 1.0f - std::exp(-accelRate * dt);
        m_desiredHorizVel.x = glm::mix(m_desiredHorizVel.x, targetVel.x, alpha);
        m_desiredHorizVel.z = glm::mix(m_desiredHorizVel.z, targetVel.z, alpha);
    }

    const bool wantsJump = input.jumpPressed && m_grounded;
    if (wantsJump) {
        m_slideTimer = 0.0f;
    }

    physics.updateCharacter(dt, m_desiredHorizVel, wantsJump, m_crouching, m_slideVel, m_slideTimer > 0.0f);

    m_position = physics.characterPosition();
    m_velocity = physics.characterVelocity();
    m_prevGrounded = m_grounded;
    m_grounded = physics.isCharacterGrounded();
    m_crouching = physics.isCharacterCrouched();

    if (!m_prevGrounded && m_grounded) {
        m_landedThisFrame = true;
        m_landingVel -= 0.72f;
    }

    const f32 targetEye = (m_slideTimer > 0.0f) ? 0.88f : (m_crouching ? 1.00f : 1.66f);
    m_eyeHeight = glm::mix(m_eyeHeight, targetEye, 1.0f - std::exp(-14.0f * dt));

    const f32 targetFov = input.adsHeld ? 52.0f : (m_slideTimer > 0.0f ? 82.0f : 75.0f);
    m_currentFovDeg = glm::mix(m_currentFovDeg, targetFov, 1.0f - std::exp(-16.0f * dt));

    if (m_grounded && m_slideTimer <= 0.0f) {
        const f32 curHoriz = glm::length(glm::vec2(m_velocity.x, m_velocity.z));
        if (curHoriz > 0.8f) {
            m_walkPhase += curHoriz * dt * 1.55f;
            const f32 stepBucket = std::floor(m_walkPhase / 3.14159265f);
            if (stepBucket > m_prevStepBucket) {
                m_prevStepBucket = stepBucket;
                m_footstepTriggered = true;
            }
        }
    }
}

glm::vec3 FpsController::eyePosition() const noexcept {
    const f32 bob = (m_grounded && m_slideTimer <= 0.0f) ? std::sin(m_walkPhase * 2.0f) * 0.025f * speedNormalized() : 0.0f;
    return m_position + glm::vec3(0.0f, m_eyeHeight + bob + m_landingDip, 0.0f);
}

glm::vec3 FpsController::forwardDir() const noexcept {
    const f32 effYaw = m_yaw + m_camKickAngles.y;
    const f32 effPitch = std::clamp(m_pitch + m_camKickAngles.x, glm::radians(-88.0f), glm::radians(88.0f));
    const f32 cp = std::cos(effPitch);
    return glm::normalize(glm::vec3(-std::sin(effYaw) * cp, std::sin(effPitch), -std::cos(effYaw) * cp));
}

glm::vec3 FpsController::rightDir() const noexcept {
    return glm::normalize(glm::cross(forwardDir(), glm::vec3(0.0f, 1.0f, 0.0f)));
}

glm::mat4 FpsController::viewMatrix() const noexcept {
    const glm::vec3 eye = eyePosition();
    const glm::vec3 fwd = forwardDir();
    const f32 shakeAmp = (m_fireShakeTimer > 0.0f) ? (m_fireShakeTimer / 0.09f) * 0.0055f : 0.0f;
    const f32 microRoll = m_camKickAngles.z + std::sin(m_totalTime * 115.0f) * shakeAmp;
    const glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 up = glm::normalize(glm::cross(right, fwd) + right * microRoll);
    return glm::lookAt(eye, eye + fwd, up);
}

f32 FpsController::speedNormalized() const noexcept {
    const f32 horiz = std::sqrt(m_velocity.x * m_velocity.x + m_velocity.z * m_velocity.z);
    return std::clamp(horiz / 7.8f, 0.0f, 1.0f);
}

} // namespace g68
