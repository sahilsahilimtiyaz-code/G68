#pragma once

#include "engine/core/InputState.hpp"
#include "engine/core/PlatformServices.hpp"
#include "engine/audio/AudioEngine.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/gameplay/FpsController.hpp"
#include "engine/gameplay/WeaponViewmodel.hpp"
#include "engine/gameplay/TelemetryHud.hpp"
#include "engine/renderer/ForwardRenderer.hpp"

namespace g68 {

class EngineApp {
public:
    bool init(const PlatformServices& platform, bool preferDiscreteGpu, bool preferFifo, bool isAndroid);
    void shutdown(const PlatformServices& platform);
    void onResize(Extent2D extent);
    void onPause();
    void onResume();
    void tick(f32 dt, InputState& input);

    Extent2D logicalExtent() const noexcept { return m_renderer.logicalExtent(); }
    u32 targetFrameRate() const noexcept { return m_renderer.qualityProfile().targetFrameRate; }

private:
    FpsController m_fps;
    WeaponViewmodel m_viewmodel;
    PhysicsWorld m_physics;
    AudioEngine m_audio;
    TelemetryHud m_hud;
    ForwardRenderer m_renderer;
    bool m_isAndroid = false;
    bool m_initialized = false;

    f32 m_totalTime = 0.0f;
    f32 m_fpsAccumTime = 0.0f;
    u32 m_fpsAccumFrames = 0;
    f32 m_smoothedFps = 60.0f;
    f32 m_smoothedFrameMs = 16.6f;
    f32 m_fireFlash = 0.0f;
    f32 m_reloadFlash = 0.0f;
    f32 m_qualityFlash = 0.0f;
    u32 m_audioRng = 0x9E3779B9u;
};

} // namespace g68
