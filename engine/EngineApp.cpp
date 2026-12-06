#include "engine/EngineApp.hpp"
#include "engine/assets/ProceduralArena.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace g68 {

bool EngineApp::init(const PlatformServices& platform, bool preferDiscreteGpu, bool preferFifo, bool isAndroid) {
    m_isAndroid = isAndroid;

    if (!m_renderer.initDevice(platform, preferDiscreteGpu)) {
        return false;
    }
    const bool astc = m_renderer.supportsAstcLdr();

    LoadedSceneData scene;
    i32 lightmapTexIdx = -1;
    ProceduralArena::buildEnvironment(false, false, scene, lightmapTexIdx);

    const bool loadedMap = GltfLoader::loadFromAsset(platform, "maps/urban_block.glb", astc, false, lightmapTexIdx, scene);
    const bool loadedWeapon = GltfLoader::loadFromAsset(platform, "weapons/rifle.glb", astc, true, -1, scene);
    if (!loadedMap || !loadedWeapon) {
        ProceduralArena::buildEnvironment(!loadedMap, !loadedWeapon, scene, lightmapTexIdx);
    }
    ProceduralArena::buildWeaponAttachments(scene);

    const glm::vec3 spawnPos(0.0f, 0.0f, 11.5f);
    if (!m_physics.init(scene.collisionTriangles, spawnPos)) {
        platform.logError("EngineApp", "Failed to initialize Jolt PhysicsWorld");
        return false;
    }

    m_audio.init(platform);
    m_hud.init();
    m_fps.reset(spawnPos, 0.0f);
    m_viewmodel.setMuzzleLocalPos(scene.weaponMuzzleLocalPos);
    m_viewmodel.setEjectionPortLocalPos(scene.weaponEjectionPortLocalPos);
    m_viewmodel.setReloadAnchors(scene.weaponLeftHandAnchor, scene.weaponMagAnchor, scene.weaponChargingHandleAnchor);
    if (scene.hasCustomAdsPose) {
        m_viewmodel.setAdsPose(scene.weaponAdsPose);
    }

    if (!m_renderer.initScene(platform, preferFifo, scene, m_hud)) {
        m_audio.shutdown();
        m_physics.shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void EngineApp::shutdown(const PlatformServices& platform) {
    if (!m_initialized) {
        return;
    }
    m_audio.shutdown();
    m_physics.shutdown();
    m_renderer.shutdown(platform);
    m_initialized = false;
}

void EngineApp::onResize(Extent2D extent) {
    if (m_initialized) {
        m_renderer.onWindowResized(extent);
    }
}

void EngineApp::onPause() {
    if (m_initialized) {
        m_audio.onPause();
    }
}

void EngineApp::onResume() {
    if (m_initialized) {
        m_audio.onResume();
    }
}

void EngineApp::tick(f32 dt, InputState& input) {
    if (!m_initialized) {
        return;
    }

    dt = std::clamp(dt, 0.0001f, 0.1f);
    m_totalTime += dt;
    m_fpsAccumTime += dt;
    ++m_fpsAccumFrames;
    if (m_fpsAccumTime >= 0.25f) {
        m_smoothedFps = static_cast<f32>(m_fpsAccumFrames) / m_fpsAccumTime;
        m_smoothedFrameMs = (m_fpsAccumTime / static_cast<f32>(m_fpsAccumFrames)) * 1000.0f;
        m_fpsAccumTime = 0.0f;
        m_fpsAccumFrames = 0;
    }

    if (input.cycleQualityPressed) {
        m_renderer.setQualityTier(GraphicsQualityProfile::nextTier(m_renderer.qualityTier()));
        input.cycleQualityPressed = false;
        m_qualityFlash = 1.0f;
    }

    const Extent2D logExt = m_renderer.logicalExtent();
    input.screenWidth = static_cast<f32>(logExt.width);
    input.screenHeight = static_cast<f32>(logExt.height);

    m_fps.update(dt, input, m_physics);
    m_viewmodel.update(dt, input, m_fps);
    m_fireFlash = std::max(0.0f, m_fireFlash - dt * 7.0f);
    m_reloadFlash = std::max(0.0f, m_reloadFlash - dt * 6.0f);
    m_qualityFlash = std::max(0.0f, m_qualityFlash - dt * 6.0f);
    if (input.reloadPressed) {
        m_reloadFlash = 1.0f;
    }
    if (m_viewmodel.firedThisFrame()) {
        m_fireFlash = 1.0f;
    }

    // Movement, ADS & reload audio events
    if (m_fps.adsJustToggled()) {
        m_audio.play(SoundId::AdsClick, 0.45f, input.adsHeld ? 1.05f : 0.92f);
    }
    if (m_fps.slideJustStarted()) {
        m_audio.play(SoundId::SlideWhoosh, 0.65f, 1.0f);
    }
    if (m_fps.footstepJustTriggered()) {
        m_audioRng = m_audioRng * 1664525u + 1013904223u;
        const f32 p = 0.92f + static_cast<f32>((m_audioRng >> 8) & 0xFFu) / 255.0f * 0.16f;
        m_audio.play(SoundId::Footstep, input.sprint ? 0.50f : 0.34f, p);
    }
    if (m_viewmodel.dryFireJustTriggered()) {
        m_audio.play(SoundId::EmptyClick, 0.72f, 1.0f);
    }
    if (m_viewmodel.reloadMagOutJustTriggered()) {
        m_audio.play(SoundId::ReloadMagOut, 0.85f, 1.0f);
    }
    if (m_viewmodel.reloadMagInJustTriggered()) {
        m_audio.play(SoundId::ReloadMagIn, 0.92f, 1.0f);
    }
    if (m_viewmodel.reloadBoltJustTriggered()) {
        m_audio.play(SoundId::ReloadBolt, 0.90f, 1.0f);
    }
    if (m_physics.consumeShellClinkEvent()) {
        m_audioRng = m_audioRng * 1664525u + 1013904223u;
        const f32 cp = 0.92f + static_cast<f32>((m_audioRng >> 8) & 0xFFu) / 255.0f * 0.18f;
        m_audio.play(SoundId::ShellClink, 0.42f, cp);
    }

    // Hitscan raycast + tracer/sparks/decals/shells/smoke/muzzle-flash + gunshot audio
    if (m_viewmodel.firedThisFrame()) {
        m_audioRng = m_audioRng * 1664525u + 1013904223u;
        const f32 pitchJitter = 0.94f + static_cast<f32>((m_audioRng >> 8) & 0xFFu) / 255.0f * 0.12f;
        const f32 volJitter = 0.88f + static_cast<f32>((m_audioRng >> 16) & 0xFFu) / 255.0f * 0.14f;
        m_audio.play(SoundId::RifleShot, volJitter, pitchJitter);

        const glm::vec3 camOrigin = m_fps.eyePosition();
        const glm::vec3 camDir = m_fps.forwardDir();
        const glm::vec3 rightDir = m_fps.rightDir();
        const glm::vec3 upDir = glm::normalize(glm::cross(rightDir, camDir));

        const f32 aspect = static_cast<f32>(std::max(1u, logExt.width)) / static_cast<f32>(std::max(1u, logExt.height));
        glm::mat4 worldProj = glm::perspective(glm::radians(m_fps.currentFovDegrees()), aspect, 0.08f, 180.0f);
        worldProj[1][1] *= -1.0f;
        const glm::mat4 invWorldViewProj = glm::inverse(worldProj * m_fps.viewMatrix());
        const glm::mat4 vmViewProj = m_viewmodel.weaponViewProjMatrix(m_fps, aspect);

        auto alignVmWorld = [&](glm::vec3 vmWorld) -> glm::vec3 {
            const glm::vec4 clip = vmViewProj * glm::vec4(vmWorld, 1.0f);
            if (clip.w <= 1e-4f) {
                return vmWorld;
            }
            const glm::vec2 ndc(clip.x / clip.w, clip.y / clip.w);
            const glm::vec4 farWorld = invWorldViewProj * glm::vec4(ndc, 1.0f, 1.0f);
            const glm::vec3 rayDir = glm::normalize(glm::vec3(farWorld) / farWorld.w - camOrigin);
            const f32 dist = std::max(0.18f, glm::length(vmWorld - camOrigin));
            return camOrigin + rayDir * dist;
        };

        const glm::vec3 muzzlePos = alignVmWorld(m_viewmodel.muzzleWorldPos(m_fps));
        const glm::vec3 portPos = alignVmWorld(m_viewmodel.ejectionPortWorldPos(m_fps));

        m_physics.spawnMuzzleFlash(muzzlePos, camDir, rightDir, upDir);
        m_physics.spawnGunSmoke(muzzlePos, camDir * 0.55f, 0.055f);
        m_physics.spawnGunSmoke(portPos, rightDir * 0.35f, 0.036f);
        m_physics.spawnEjectedShell(portPos, camDir, rightDir, upDir);

        RayHitResult hit;
        if (m_physics.castBulletRay(camOrigin, camDir, 150.0f, hit)) {
            m_physics.spawnTracer(muzzlePos, hit.point);
            m_physics.spawnImpactSparks(hit.point, hit.normal);
            m_physics.spawnImpactDecal(hit.point, hit.normal);
            const bool nearMetal = (std::abs(hit.point.y - 0.75f) < 0.8f) && (std::abs(hit.point.x) > 2.0f);
            m_audio.play(nearMetal ? SoundId::ImpactMetal : SoundId::ImpactConcrete, 0.45f, pitchJitter);
        } else {
            m_physics.spawnTracer(muzzlePos, camOrigin + camDir * 90.0f);
        }
    }

    m_physics.updateEffects(dt, m_fps.eyePosition());

    // Consume single-frame deltas
    input.lookDeltaX = 0.0f;
    input.lookDeltaY = 0.0f;
    input.fireJustPressed = false;
    input.jumpPressed = false;
    input.reloadPressed = false;

    m_renderer.renderFrame(m_fps, m_viewmodel, m_physics, m_hud, input,
                           m_totalTime, m_smoothedFps, m_smoothedFrameMs,
                           m_fireFlash, m_reloadFlash, m_qualityFlash,
                           m_audio.statusText(), m_isAndroid);
}

} // namespace g68
