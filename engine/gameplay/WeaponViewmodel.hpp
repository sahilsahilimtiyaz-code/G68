#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/InputState.hpp"
#include "engine/assets/GltfLoader.hpp"
#include "engine/gameplay/FpsController.hpp"
#include <glm/glm.hpp>

namespace g68 {

enum class WeaponState : u8 {
    Ready = 0,
    Firing = 1,
    ReloadTactical = 2,
    ReloadEmpty = 3,
};

struct SpringVec3 {
    glm::vec3 value{0.0f};
    glm::vec3 velocity{0.0f};

    void step(f32 dt, f32 stiffness, f32 damping) noexcept;
    void impulse(glm::vec3 dv) noexcept { velocity += dv; }
    void reset() noexcept {
        value = glm::vec3(0.0f);
        velocity = glm::vec3(0.0f);
    }
};

// Configurable alignment & pose constants for loaded 1P weapon viewmodels (.glb or procedural)
struct ViewmodelAlignmentConfig {
    f32 targetLongestAxisMeters = 0.78f;
    f32 yawOffsetDeg = 0.0f;
    f32 pitchOffsetDeg = 0.0f;
    f32 rollOffsetDeg = 0.0f;
    glm::vec3 localOffset{0.0f, 0.0f, 0.0f};
    f32 viewmodelFovDeg = 60.0f;
    glm::vec3 hipPose{0.19f, -0.175f, -0.33f};
    glm::vec3 adsPose{0.0f, -0.165f, -0.10f};
};

class WeaponViewmodel {
public:
    static constexpr u32 kMagCapacity = 30;
    static constexpr u32 kStartingReserve = 120;
    static constexpr f32 kFireIntervalSec = 0.08f; // 750 RPM
    static constexpr f32 kReloadTacticalSec = 2.0f;
    static constexpr f32 kReloadEmptySec = 2.5f;

    void setConfig(const ViewmodelAlignmentConfig& cfg) noexcept { m_config = cfg; }
    const ViewmodelAlignmentConfig& config() const noexcept { return m_config; }
    void setAdsPose(glm::vec3 adsPose) noexcept { m_config.adsPose = adsPose; }
    void setMuzzleLocalPos(glm::vec3 localPos) noexcept { m_muzzleLocalPos = localPos; }
    void setEjectionPortLocalPos(glm::vec3 localPos) noexcept { m_ejectionPortLocalPos = localPos; }
    void setReloadAnchors(glm::vec3 leftHand, glm::vec3 mag, glm::vec3 chargingHandle) noexcept {
        m_leftHandAnchor = leftHand;
        m_magAnchor = mag;
        m_chargingHandleAnchor = chargingHandle;
    }

    void update(f32 dt, const InputState& input, FpsController& fps) noexcept;

    glm::mat4 weaponRootMatrix(const FpsController& fps) const noexcept;
    glm::mat4 partLocalTransform(WeaponPartRole role) const noexcept;
    glm::mat4 weaponViewProjMatrix(const FpsController& fps, f32 aspect) const noexcept;
    glm::vec3 muzzleWorldPos(const FpsController& fps) const noexcept;
    glm::vec3 ejectionPortWorldPos(const FpsController& fps) const noexcept;

    f32 fovDegrees() const noexcept { return m_config.viewmodelFovDeg; }
    f32 adsBlend() const noexcept { return m_adsBlend; }
    f32 muzzleFlashIntensity() const noexcept { return m_muzzleFlash; }
    f32 shootBlurIntensity() const noexcept { return m_shootBlur; }

    WeaponState state() const noexcept { return m_state; }
    bool isReloading() const noexcept {
        return m_state == WeaponState::ReloadTactical || m_state == WeaponState::ReloadEmpty;
    }
    f32 reloadProgress() const noexcept;
    u32 magAmmo() const noexcept { return m_magAmmo; }
    u32 reserveAmmo() const noexcept { return m_reserveAmmo; }

    bool firedThisFrame() const noexcept { return m_firedThisFrame; }
    bool dryFireJustTriggered() const noexcept { return m_dryFireTriggered; }
    bool reloadMagOutJustTriggered() const noexcept { return m_reloadMagOutTriggered; }
    bool reloadMagInJustTriggered() const noexcept { return m_reloadMagInTriggered; }
    bool reloadBoltJustTriggered() const noexcept { return m_reloadBoltTriggered; }

private:
    void beginReload(bool emptyReload) noexcept;

    ViewmodelAlignmentConfig m_config{};
    glm::vec3 m_muzzleLocalPos{0.0f, 0.012f, -0.45f};
    glm::vec3 m_ejectionPortLocalPos{0.025f, 0.015f, -0.02f};
    glm::vec3 m_leftHandAnchor{0.0f, 0.085f, -0.32f};
    glm::vec3 m_magAnchor{0.0f, 0.040f, -0.155f};
    glm::vec3 m_chargingHandleAnchor{0.0f, 0.135f, 0.0f};

    WeaponState m_state = WeaponState::Ready;
    u32 m_magAmmo = kMagCapacity;
    u32 m_reserveAmmo = kStartingReserve;

    SpringVec3 m_posSpring{};
    SpringVec3 m_rotSpring{}; // x = pitch, y = yaw, z = roll (radians)

    f32 m_adsBlend = 0.0f;
    f32 m_sprintBlend = 0.0f;
    f32 m_slideBlend = 0.0f;
    f32 m_reloadTimer = 0.0f;
    f32 m_reloadDuration = kReloadTacticalSec;
    f32 m_fireCooldown = 0.0f;
    f32 m_muzzleFlash = 0.0f;
    f32 m_shootBlur = 0.0f;
    f32 m_boltCycle = 0.0f;
    f32 m_triggerPull = 0.0f;
    f32 m_swayX = 0.0f;
    f32 m_swayY = 0.0f;
    f32 m_bobX = 0.0f;
    f32 m_bobY = 0.0f;
    u32 m_rngState = 0x7A2B91C3u;

    bool m_firedThisFrame = false;
    bool m_dryFireTriggered = false;
    bool m_reloadMagOutTriggered = false;
    bool m_reloadMagInTriggered = false;
    bool m_reloadBoltTriggered = false;
    bool m_cueOutPlayed = false;
    bool m_cueInPlayed = false;
    bool m_cueBoltPlayed = false;
};

} // namespace g68
