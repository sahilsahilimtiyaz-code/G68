#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/LinearArena.hpp"
#include "engine/assets/GltfLoader.hpp"
#include <glm/glm.hpp>
#include <memory>

namespace g68 {

struct RayHitResult {
    bool hit = false;
    f32 distance = 0.0f;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

struct TracerVertex {
    glm::vec3 pos;
    glm::vec4 color;
};

struct ParticleVertex {
    glm::vec3 pos;
    glm::vec2 uv;
    glm::vec4 color;
    f32 mode; // 0 = drifting smoke puff, 1 = bullet-hole decal
};

struct TracerEffect {
    glm::vec3 start{0.0f};
    glm::vec3 end{0.0f};
    f32 life = 0.0f;
    f32 maxLife = 0.09f;
};

struct ImpactSpark {
    glm::vec3 pos{0.0f};
    glm::vec3 vel{0.0f};
    f32 life = 0.0f;
    f32 maxLife = 0.24f;
};

struct MuzzleFlashBurst {
    glm::vec3 pos{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    f32 roll = 0.0f;
    f32 size = 0.14f;
    f32 life = 0.0f;
    f32 maxLife = 0.038f;
};

struct EjectedShell {
    glm::vec3 pos{0.0f};
    glm::vec3 vel{0.0f};
    glm::vec3 rotEuler{0.0f};
    glm::vec3 angVel{0.0f};
    f32 life = 0.0f;
    f32 floorY = 0.015f;
    bool bounced = false;
};

struct SmokePuff {
    glm::vec3 pos{0.0f};
    glm::vec3 vel{0.0f};
    f32 size = 0.05f;
    f32 growth = 0.14f;
    f32 life = 0.0f;
    f32 maxLife = 1.0f;
};

struct BulletDecal {
    glm::vec3 pos{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec3 tangent{1.0f, 0.0f, 0.0f};
    f32 size = 0.065f;
    f32 life = 0.0f;
    f32 maxLife = 14.0f;
};

class PhysicsWorld {
public:
    static constexpr f32 kFixedDt = 1.0f / 60.0f;
    static constexpr size_t kMaxTracers = 32;
    static constexpr size_t kMaxSparks = 64;
    static constexpr size_t kMaxFlashes = 16;
    static constexpr size_t kMaxShells = 48;
    static constexpr size_t kMaxSmoke = 64;
    static constexpr size_t kMaxDecals = 64;
    static constexpr size_t kMaxTracerVertices = (kMaxTracers + kMaxSparks + kMaxFlashes * 3) * 6;
    static constexpr size_t kMaxParticleVertices = (kMaxSmoke + kMaxDecals) * 6;

    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    bool init(const std::vector<CollisionTriangle>& mapTriangles, glm::vec3 spawnPos);
    void shutdown();

    void updateCharacter(f32 frameDt,
                         glm::vec3 desiredHorizVel,
                         bool wantsJump,
                         bool wantsCrouch,
                         glm::vec3 slideVelocity,
                         bool sliding);

    bool castBulletRay(glm::vec3 origin, glm::vec3 dir, f32 maxDist, RayHitResult& outHit) const;

    // Zero-allocation fixed-pool FX spawners
    void spawnTracer(glm::vec3 start, glm::vec3 end) noexcept;
    void spawnImpactSparks(glm::vec3 point, glm::vec3 normal) noexcept;
    void spawnImpactDecal(glm::vec3 point, glm::vec3 normal) noexcept;
    void spawnMuzzleFlash(glm::vec3 pos, glm::vec3 forward, glm::vec3 right, glm::vec3 up) noexcept;
    void spawnGunSmoke(glm::vec3 pos, glm::vec3 initialVel, f32 initialSize) noexcept;
    void spawnEjectedShell(glm::vec3 portPos, glm::vec3 forward, glm::vec3 right, glm::vec3 up) noexcept;

    void updateEffects(f32 dt, glm::vec3 cameraPos) noexcept;
    bool consumeShellClinkEvent() noexcept;

    const TracerVertex* effectVertices() const noexcept { return m_effectVertices.data(); }
    u32 effectVertexCount() const noexcept { return static_cast<u32>(m_effectVertices.size()); }

    const ParticleVertex* particleVertices() const noexcept { return m_particleVertices.data(); }
    u32 particleVertexCount() const noexcept { return static_cast<u32>(m_particleVertices.size()); }

    const EjectedShell* shells() const noexcept { return m_shells.data(); }
    u32 shellCount() const noexcept { return static_cast<u32>(m_shells.size()); }

    glm::vec3 characterPosition() const noexcept;
    glm::vec3 characterVelocity() const noexcept;
    bool isCharacterGrounded() const noexcept;
    bool isCharacterCrouched() const noexcept;
    u32 bodyCount() const noexcept;
    f32 lastHitDistance() const noexcept { return m_lastHitDistance; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;

    FixedFrameBuffer<TracerEffect> m_tracers;
    FixedFrameBuffer<ImpactSpark> m_sparks;
    FixedFrameBuffer<MuzzleFlashBurst> m_flashes;
    FixedFrameBuffer<EjectedShell> m_shells;
    FixedFrameBuffer<SmokePuff> m_smoke;
    FixedFrameBuffer<BulletDecal> m_decals;
    FixedFrameBuffer<TracerVertex> m_effectVertices;
    FixedFrameBuffer<ParticleVertex> m_particleVertices;

    glm::vec3 m_prevCharPos{0.0f};
    glm::vec3 m_currCharPos{0.0f};
    f32 m_accumulator = 0.0f;
    mutable f32 m_lastHitDistance = 0.0f;
    u32 m_rngState = 0x1337BEEFu;
    bool m_shellClinkPending = false;
    bool m_pendingJump = false;
};

} // namespace g68
