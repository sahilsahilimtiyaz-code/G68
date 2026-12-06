#include "engine/gameplay/WeaponViewmodel.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace g68 {

namespace {

f32 nextSignedRand(u32& state) noexcept {
    state = state * 1664525u + 1013904223u;
    const f32 u = static_cast<f32>((state >> 8) & 0x00FFFFFFu) / static_cast<f32>(0x00800000u);
    return u - 1.0f;
}

f32 smoothBell(f32 x, f32 start, f32 end) noexcept {
    if (x <= start || x >= end) {
        return 0.0f;
    }
    const f32 t = (x - start) / (end - start);
    return std::sin(t * 3.14159265f);
}

f32 smoothStep01(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

} // namespace

void SpringVec3::step(f32 dt, f32 stiffness, f32 damping) noexcept {
    f32 rem = dt;
    while (rem > 1e-5f) {
        const f32 h = std::min(rem, 0.004f);
        const glm::vec3 f = -stiffness * value - damping * velocity;
        velocity += f * h;
        value += velocity * h;
        rem -= h;
    }
}

void WeaponViewmodel::beginReload(bool emptyReload) noexcept {
    if (m_reserveAmmo == 0 || m_magAmmo >= kMagCapacity || isReloading()) {
        return;
    }
    m_state = emptyReload ? WeaponState::ReloadEmpty : WeaponState::ReloadTactical;
    m_reloadTimer = 0.0f;
    m_reloadDuration = emptyReload ? kReloadEmptySec : kReloadTacticalSec;
    m_cueOutPlayed = false;
    m_cueInPlayed = false;
    m_cueBoltPlayed = false;
}

void WeaponViewmodel::update(f32 dt, const InputState& input, FpsController& fps) noexcept {
    dt = std::clamp(dt, 0.0001f, 0.05f);
    m_firedThisFrame = false;
    m_dryFireTriggered = false;
    m_reloadMagOutTriggered = false;
    m_reloadMagInTriggered = false;
    m_reloadBoltTriggered = false;

    m_shootBlur = std::max(0.0f, m_shootBlur - dt * 11.0f);
    m_muzzleFlash = std::max(0.0f, m_muzzleFlash - dt * 24.0f);
    m_boltCycle = std::max(0.0f, m_boltCycle - dt * 16.0f);
    m_triggerPull = std::max(0.0f, m_triggerPull - dt * 12.0f);

    if (fps.landedThisFrame()) {
        m_posSpring.impulse({0.0f, -0.45f, 0.08f});
        m_rotSpring.impulse({-0.55f, 0.0f, 0.25f});
    }

    // Manual reload request
    if (input.reloadPressed && !isReloading() && m_magAmmo < kMagCapacity && m_reserveAmmo > 0) {
        beginReload(m_magAmmo == 0);
    }

    // Reload state machine progression + synchronized mechanical audio cues
    if (isReloading()) {
        m_reloadTimer += dt;
        const f32 t = m_reloadTimer;

        if (!m_cueOutPlayed && t >= 0.24f) {
            m_cueOutPlayed = true;
            m_reloadMagOutTriggered = true;
            m_posSpring.impulse({-0.06f, -0.18f, 0.04f});
            m_rotSpring.impulse({-0.25f, 0.15f, -0.20f});
        }
        if (!m_cueInPlayed && t >= 1.28f) {
            m_cueInPlayed = true;
            m_reloadMagInTriggered = true;
            m_posSpring.impulse({0.04f, 0.34f, -0.05f});
            m_rotSpring.impulse({0.42f, -0.12f, 0.18f});
        }
        if (m_state == WeaponState::ReloadEmpty && !m_cueBoltPlayed && t >= 1.88f) {
            m_cueBoltPlayed = true;
            m_reloadBoltTriggered = true;
            m_posSpring.impulse({-0.05f, -0.10f, 0.28f});
            m_rotSpring.impulse({0.35f, 0.18f, -0.25f});
        }

        if (m_reloadTimer >= m_reloadDuration) {
            const u32 needed = kMagCapacity - m_magAmmo;
            const u32 take = std::min(needed, m_reserveAmmo);
            m_magAmmo += take;
            m_reserveAmmo -= take;
            m_state = WeaponState::Ready;
            m_reloadTimer = 0.0f;
        }
    }

    // ADS, tactical sprint, and slide pose blends
    const f32 targetAds = (input.adsHeld && !isReloading() && !fps.isSprinting()) ? 1.0f : 0.0f;
    m_adsBlend = glm::mix(m_adsBlend, targetAds, 1.0f - std::exp(-16.0f * dt));

    const f32 targetSprint = (fps.isSprinting() && !isReloading()) ? 1.0f : 0.0f;
    m_sprintBlend = glm::mix(m_sprintBlend, targetSprint, 1.0f - std::exp(-12.0f * dt));

    const f32 targetSlide = (fps.isSliding() && !input.adsHeld && !isReloading()) ? 1.0f : 0.0f;
    m_slideBlend = glm::mix(m_slideBlend, targetSlide, 1.0f - std::exp(-12.0f * dt));

    // Look inertia sway + Figure-8 movement bob
    const f32 swayScale = glm::mix(1.0f, 0.20f, m_adsBlend);
    m_swayX = glm::mix(m_swayX, std::clamp(-input.lookDeltaX * 1.45f * swayScale, -0.042f, 0.042f), 1.0f - std::exp(-14.0f * dt));
    m_swayY = glm::mix(m_swayY, std::clamp(-input.lookDeltaY * 1.45f * swayScale, -0.042f, 0.042f), 1.0f - std::exp(-14.0f * dt));

    const f32 phase = fps.walkCyclePhase();
    const f32 bobAmp = fps.speedNormalized() * glm::mix(1.0f, 0.18f, m_adsBlend) * (1.0f - m_slideBlend * 0.7f);
    const f32 targetBobX = std::sin(phase) * 0.011f * bobAmp;
    const f32 targetBobY = -std::abs(std::cos(phase)) * 0.010f * bobAmp;
    m_bobX = glm::mix(m_bobX, targetBobX, 1.0f - std::exp(-16.0f * dt));
    m_bobY = glm::mix(m_bobY, targetBobY, 1.0f - std::exp(-16.0f * dt));

    // Full-auto 750 RPM firing + spring impulses
    m_fireCooldown = std::max(0.0f, m_fireCooldown - dt);
    if (!isReloading()) {
        if ((input.fireHeld || input.fireJustPressed) && m_fireCooldown <= 0.0f) {
            if (m_magAmmo > 0) {
                --m_magAmmo;
                m_state = WeaponState::Firing;
                m_fireCooldown = kFireIntervalSec;
                m_muzzleFlash = 1.0f;
                m_shootBlur = 1.0f;
                m_boltCycle = 1.0f;
                m_triggerPull = 1.0f;
                m_firedThisFrame = true;

                const f32 adsMult = glm::mix(1.0f, 0.50f, m_adsBlend);
                const f32 rSide = nextSignedRand(m_rngState);
                const f32 rYaw = nextSignedRand(m_rngState);
                const f32 rRoll = nextSignedRand(m_rngState);

                // Rearward shoulder kick + pitch climb + randomized yaw/roll
                m_posSpring.impulse(glm::vec3(rSide * 0.10f, 0.14f, 0.96f) * adsMult);
                m_rotSpring.impulse(glm::vec3(0.92f, rYaw * 0.45f, rRoll * 0.65f) * adsMult);

                fps.addCameraKick(0.11f * adsMult, rYaw * 0.045f * adsMult, rRoll * 0.12f * adsMult);
                fps.notifyWeaponFired();
            } else if (input.fireJustPressed) {
                m_dryFireTriggered = true;
                m_fireCooldown = 0.25f;
                m_posSpring.impulse({0.0f, -0.06f, 0.08f});
                if (m_reserveAmmo > 0) {
                    beginReload(true);
                }
            } else {
                m_state = WeaponState::Ready;
            }
        } else if (!input.fireHeld) {
            m_state = WeaponState::Ready;
        }
    }

    // Step critically damped springs (pos & rot)
    m_posSpring.step(dt, 240.0f, 28.0f);
    m_rotSpring.step(dt, 220.0f, 25.0f);
}

f32 WeaponViewmodel::reloadProgress() const noexcept {
    if (!isReloading() || m_reloadDuration <= 1e-4f) {
        return 0.0f;
    }
    return std::clamp(m_reloadTimer / m_reloadDuration, 0.0f, 1.0f);
}

glm::mat4 WeaponViewmodel::weaponRootMatrix(const FpsController& fps) const noexcept {
    const glm::mat4 camWorld = glm::inverse(fps.viewMatrix());
    glm::vec3 localPos = glm::mix(m_config.hipPose, m_config.adsPose, m_adsBlend);
    localPos.x += m_swayX * 0.35f + m_bobX + m_posSpring.value.x;
    localPos.y += m_swayY * 0.35f + m_bobY + m_posSpring.value.y;
    localPos.z += m_posSpring.value.z;

    // Angled tactical sprint offset
    localPos += glm::vec3(-0.045f, -0.045f, 0.03f) * m_sprintBlend;

    f32 yawRad = m_rotSpring.value.y - m_swayX * 0.45f + glm::radians(30.0f) * m_sprintBlend;
    f32 pitchRad = m_rotSpring.value.x + m_swayY * 0.45f + glm::radians(-14.0f) * m_sprintBlend;
    f32 rollRad = m_rotSpring.value.z + glm::radians(-14.0f) * m_sprintBlend + glm::radians(-18.0f) * m_slideBlend;

    // Smooth tactical / empty reload keyframe pose
    if (isReloading()) {
        const f32 p = reloadProgress();
        const f32 tiltEnvelope = smoothBell(p, 0.0f, 0.92f);
        const f32 slamBump = smoothBell(p, 0.56f, 0.72f);
        const f32 boltRack = (m_state == WeaponState::ReloadEmpty) ? smoothBell(p, 0.72f, 0.94f) : 0.0f;

        localPos += glm::vec3(-0.035f, -0.055f + 0.022f * slamBump - 0.015f * boltRack, 0.045f + 0.025f * boltRack) * tiltEnvelope;
        rollRad += glm::radians(28.0f) * tiltEnvelope - glm::radians(10.0f) * boltRack;
        pitchRad += glm::radians(16.0f) * tiltEnvelope + glm::radians(6.0f) * slamBump;
        yawRad += glm::radians(18.0f) * tiltEnvelope;
    }

    glm::mat4 root = camWorld;
    root = glm::translate(root, localPos);
    root = glm::rotate(root, yawRad, {0.0f, 1.0f, 0.0f});
    root = glm::rotate(root, pitchRad, {1.0f, 0.0f, 0.0f});
    root = glm::rotate(root, rollRad, {0.0f, 0.0f, 1.0f});
    return root;
}

glm::mat4 WeaponViewmodel::partLocalTransform(WeaponPartRole role) const noexcept {
    glm::mat4 m(1.0f);
    if (role == WeaponPartRole::Magazine && isReloading()) {
        const f32 t = m_reloadTimer;
        // Drop mag down smoothly between [0.22s .. 1.32s] then snap into magwell
        f32 drop = 0.0f;
        if (t >= 0.22f && t < 0.72f) {
            drop = (t - 0.22f) / 0.50f;
        } else if (t >= 0.72f && t < 0.92f) {
            drop = 1.0f;
        } else if (t >= 0.92f && t < 1.32f) {
            drop = 1.0f - (t - 0.92f) / 0.40f;
        }
        drop = smoothStep01(drop);
        m = glm::translate(m, {0.0f, -0.26f * drop, 0.02f * drop});
        m = glm::rotate(m, glm::radians(-16.0f * drop), {1.0f, 0.0f, 0.0f});
    } else if (role == WeaponPartRole::Bolt || role == WeaponPartRole::ChargingHandle) {
        f32 pullZ = m_boltCycle * 0.068f;
        if (m_state == WeaponState::ReloadEmpty) {
            if (m_reloadTimer < 1.92f) {
                pullZ = std::max(pullZ, 0.055f); // Bolt locked back while empty
            } else if (m_reloadTimer < 2.24f && role == WeaponPartRole::ChargingHandle) {
                pullZ = std::max(pullZ, smoothBell(m_reloadTimer, 1.90f, 2.24f) * 0.082f);
            }
        }
        m = glm::translate(m, {0.0f, 0.0f, pullZ});
    } else if (role == WeaponPartRole::Trigger) {
        m = glm::translate(m, {0.0f, 0.0f, m_triggerPull * 0.008f});
    } else if (role == WeaponPartRole::LeftHand && isReloading()) {
        // Animate support hand off handguard -> pull/insert magazine -> rack charging handle on empty reload
        const f32 t = m_reloadTimer;
        const glm::vec3 toMag = m_magAnchor - m_leftHandAnchor;
        const glm::vec3 toBolt = (m_chargingHandleAnchor + glm::vec3(-0.025f, 0.008f, 0.015f)) - m_leftHandAnchor;

        glm::vec3 offset(0.0f);
        if (t < 0.22f) {
            offset = toMag * smoothStep01(t / 0.22f);
        } else if (t < 0.72f) {
            const f32 drop = smoothStep01((t - 0.22f) / 0.50f);
            offset = toMag + glm::vec3(-0.02f * drop, -0.26f * drop, 0.02f * drop);
        } else if (t < 0.92f) {
            offset = toMag + glm::vec3(-0.02f, -0.26f, 0.02f);
        } else if (t < 1.32f) {
            const f32 drop = 1.0f - smoothStep01((t - 0.92f) / 0.40f);
            offset = toMag + glm::vec3(-0.02f * drop, -0.26f * drop, 0.02f * drop);
        } else if (m_state == WeaponState::ReloadEmpty) {
            if (t < 1.88f) {
                const f32 u = smoothStep01((t - 1.32f) / 0.56f);
                offset = glm::mix(toMag, toBolt, u);
            } else if (t < 2.24f) {
                const f32 rack = smoothBell(t, 1.90f, 2.24f);
                offset = toBolt + glm::vec3(0.0f, 0.0f, rack * 0.082f);
            } else {
                const f32 u = smoothStep01((t - 2.24f) / 0.26f);
                offset = glm::mix(toBolt, glm::vec3(0.0f), u);
            }
        } else {
            const f32 u = smoothStep01((t - 1.32f) / 0.58f);
            offset = glm::mix(toMag, glm::vec3(0.0f), u);
        }
        m = glm::translate(m, offset);
    }
    return m;
}

glm::mat4 WeaponViewmodel::weaponViewProjMatrix(const FpsController& fps, f32 aspect) const noexcept {
    const f32 fovDeg = glm::mix(m_config.viewmodelFovDeg, m_config.viewmodelFovDeg * 0.85f, m_adsBlend);
    glm::mat4 proj = glm::perspective(glm::radians(fovDeg), std::max(aspect, 0.1f), 0.03f, 4.0f);
    proj[1][1] *= -1.0f;
    return proj * fps.viewMatrix();
}

glm::vec3 WeaponViewmodel::muzzleWorldPos(const FpsController& fps) const noexcept {
    return glm::vec3(weaponRootMatrix(fps) * glm::vec4(m_muzzleLocalPos, 1.0f));
}

glm::vec3 WeaponViewmodel::ejectionPortWorldPos(const FpsController& fps) const noexcept {
    return glm::vec3(weaponRootMatrix(fps) * glm::vec4(m_ejectionPortLocalPos, 1.0f));
}

} // namespace g68
