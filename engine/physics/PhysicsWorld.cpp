#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>

#include "engine/physics/PhysicsWorld.hpp"
#include <algorithm>
#include <cmath>
#include <thread>

namespace g68 {

namespace {

namespace Layers {
static constexpr JPH::ObjectLayer NON_MOVING = 0;
static constexpr JPH::ObjectLayer MOVING = 1;
static constexpr JPH::uint NUM_LAYERS = 2;
} // namespace Layers

namespace BroadPhaseLayers {
static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
static constexpr JPH::BroadPhaseLayer MOVING(1);
static constexpr JPH::uint NUM_LAYERS(2);
} // namespace BroadPhaseLayers

class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        mObjectToBroadPhase[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
        mObjectToBroadPhase[Layers::MOVING] = BroadPhaseLayers::MOVING;
    }

    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }

    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override {
        return mObjectToBroadPhase[inLayer];
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
        switch (static_cast<JPH::BroadPhaseLayer::Type>(inLayer)) {
            case 0: return "NON_MOVING";
            case 1: return "MOVING";
            default: return "INVALID";
        }
    }
#endif

private:
    JPH::BroadPhaseLayer mObjectToBroadPhase[Layers::NUM_LAYERS];
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override {
        switch (inLayer1) {
            case Layers::NON_MOVING:
                return inLayer2 == BroadPhaseLayers::MOVING;
            case Layers::MOVING:
                return true;
            default:
                return false;
        }
    }
};

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override {
        switch (inObject1) {
            case Layers::NON_MOVING:
                return inObject2 == Layers::MOVING;
            case Layers::MOVING:
                return true;
            default:
                return false;
        }
    }
};

f32 nextRandFloat(u32& state) noexcept {
    state = state * 1664525u + 1013904223u;
    return static_cast<f32>((state >> 8) & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

bool gJoltGlobalInitialized = false;

} // namespace

struct PhysicsWorld::Impl {
    BPLayerInterfaceImpl bpLayerInterface;
    ObjectVsBroadPhaseLayerFilterImpl objVsBpFilter;
    ObjectLayerPairFilterImpl objVsObjFilter;

    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    std::unique_ptr<JPH::JobSystemThreadPool> jobSystem;
    std::unique_ptr<JPH::PhysicsSystem> physicsSystem;

    JPH::RefConst<JPH::Shape> standingShape;
    JPH::RefConst<JPH::Shape> crouchingShape;
    JPH::Ref<JPH::CharacterVirtual> character;

    JPH::BodyID mapBodyId;
    bool isCrouched = false;
    bool initialized = false;
};

PhysicsWorld::PhysicsWorld() : m_impl(std::make_unique<Impl>()) {
    m_tracers.init(kMaxTracers);
    m_sparks.init(kMaxSparks);
    m_flashes.init(kMaxFlashes);
    m_shells.init(kMaxShells);
    m_smoke.init(kMaxSmoke);
    m_decals.init(kMaxDecals);
    m_effectVertices.init(kMaxTracerVertices);
    m_particleVertices.init(kMaxParticleVertices);
}

PhysicsWorld::~PhysicsWorld() {
    shutdown();
}

bool PhysicsWorld::init(const std::vector<CollisionTriangle>& mapTriangles, glm::vec3 spawnPos) {
    if (!gJoltGlobalInitialized) {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        gJoltGlobalInitialized = true;
    }

    m_impl->tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(8 * 1024 * 1024);
    const unsigned hwThreads = std::thread::hardware_concurrency();
    const int workerCount = std::clamp(static_cast<int>(hwThreads > 2 ? hwThreads - 1 : 2), 1, 4);
    m_impl->jobSystem = std::make_unique<JPH::JobSystemThreadPool>(
        JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workerCount);

    m_impl->physicsSystem = std::make_unique<JPH::PhysicsSystem>();
    m_impl->physicsSystem->Init(1024, 0, 1024, 1024,
                                m_impl->bpLayerInterface,
                                m_impl->objVsBpFilter,
                                m_impl->objVsObjFilter);
    m_impl->physicsSystem->SetGravity(JPH::Vec3(0.0f, -18.0f, 0.0f));

    JPH::BodyInterface& bodyInterface = m_impl->physicsSystem->GetBodyInterface();

    if (!mapTriangles.empty()) {
        JPH::TriangleList joltTris;
        joltTris.reserve(mapTriangles.size());
        for (const CollisionTriangle& t : mapTriangles) {
            joltTris.emplace_back(
                JPH::Float3(t.a.x, t.a.y, t.a.z),
                JPH::Float3(t.b.x, t.b.y, t.b.z),
                JPH::Float3(t.c.x, t.c.y, t.c.z)
            );
        }
        JPH::MeshShapeSettings meshSettings(std::move(joltTris));
        meshSettings.SetEmbedded();
        auto shapeRes = meshSettings.Create();
        if (shapeRes.HasError()) {
            return false;
        }
        JPH::BodyCreationSettings mapSettings(
            shapeRes.Get(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
            JPH::EMotionType::Static, Layers::NON_MOVING);
        m_impl->mapBodyId = bodyInterface.CreateAndAddBody(mapSettings, JPH::EActivation::DontActivate);
    } else {
        JPH::BoxShapeSettings floorSettings(JPH::Vec3(48.0f, 0.25f, 48.0f));
        floorSettings.SetEmbedded();
        JPH::BodyCreationSettings floorBody(
            floorSettings.Create().Get(), JPH::RVec3(0.0, -0.25, 0.0), JPH::Quat::sIdentity(),
            JPH::EMotionType::Static, Layers::NON_MOVING);
        m_impl->mapBodyId = bodyInterface.CreateAndAddBody(floorBody, JPH::EActivation::DontActivate);
    }

    // Standing capsule: total height 1.80m (radius 0.35, halfHeight 0.55), base at y=0
    {
        JPH::CapsuleShapeSettings cap(0.55f, 0.35f);
        cap.SetEmbedded();
        JPH::RotatedTranslatedShapeSettings rt(JPH::Vec3(0.0f, 0.90f, 0.0f), JPH::Quat::sIdentity(), cap.Create().Get());
        rt.SetEmbedded();
        m_impl->standingShape = rt.Create().Get();
    }
    // Crouching/sliding capsule: total height 1.05m (radius 0.35, halfHeight 0.175), base at y=0
    {
        JPH::CapsuleShapeSettings cap(0.175f, 0.35f);
        cap.SetEmbedded();
        JPH::RotatedTranslatedShapeSettings rt(JPH::Vec3(0.0f, 0.525f, 0.0f), JPH::Quat::sIdentity(), cap.Create().Get());
        rt.SetEmbedded();
        m_impl->crouchingShape = rt.Create().Get();
    }

    JPH::CharacterVirtualSettings charSettings;
    charSettings.mMaxSlopeAngle = JPH::DegreesToRadians(48.0f);
    charSettings.mMaxStrength = 100.0f;
    charSettings.mShape = m_impl->standingShape;
    charSettings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -0.35f);
    charSettings.mCharacterPadding = 0.02f;
    charSettings.mPenetrationRecoverySpeed = 1.0f;
    charSettings.mPredictiveContactDistance = 0.1f;

    m_impl->character = new JPH::CharacterVirtual(
        &charSettings,
        JPH::RVec3(spawnPos.x, spawnPos.y, spawnPos.z),
        JPH::Quat::sIdentity(),
        0,
        m_impl->physicsSystem.get());

    m_impl->physicsSystem->OptimizeBroadPhase();
    m_prevCharPos = spawnPos;
    m_currCharPos = spawnPos;
    m_accumulator = 0.0f;
    m_pendingJump = false;
    m_impl->initialized = true;
    return true;
}

void PhysicsWorld::shutdown() {
    if (!m_impl || !m_impl->initialized) {
        return;
    }
    m_impl->character = nullptr;
    m_impl->standingShape = nullptr;
    m_impl->crouchingShape = nullptr;

    if (m_impl->physicsSystem && !m_impl->mapBodyId.IsInvalid()) {
        JPH::BodyInterface& bi = m_impl->physicsSystem->GetBodyInterface();
        bi.RemoveBody(m_impl->mapBodyId);
        bi.DestroyBody(m_impl->mapBodyId);
    }

    m_impl->physicsSystem.reset();
    m_impl->jobSystem.reset();
    m_impl->tempAllocator.reset();
    m_impl->initialized = false;
}

void PhysicsWorld::updateCharacter(f32 frameDt,
                                   glm::vec3 desiredHorizVel,
                                   bool wantsJump,
                                   bool wantsCrouch,
                                   glm::vec3 slideVelocity,
                                   bool sliding) {
    if (!m_impl->initialized || !m_impl->character) {
        return;
    }

    frameDt = std::clamp(frameDt, 0.0001f, 0.05f);
    m_accumulator += frameDt;
    if (wantsJump) {
        m_pendingJump = true;
    }

    JPH::DefaultBroadPhaseLayerFilter bpFilter = m_impl->physicsSystem->GetDefaultBroadPhaseLayerFilter(Layers::MOVING);
    JPH::DefaultObjectLayerFilter objFilter = m_impl->physicsSystem->GetDefaultLayerFilter(Layers::MOVING);
    JPH::BodyFilter bodyFilter;
    JPH::ShapeFilter shapeFilter;

    // Handle crouch / stand capsule transition cleanly
    const bool targetCrouch = wantsCrouch || sliding;
    if (targetCrouch != m_impl->isCrouched) {
        const JPH::Shape* nextShape = targetCrouch ? m_impl->crouchingShape.GetPtr() : m_impl->standingShape.GetPtr();
        const f32 maxPenetration = 1.5f * m_impl->physicsSystem->GetPhysicsSettings().mPenetrationSlop;
        if (m_impl->character->SetShape(nextShape, maxPenetration, bpFilter, objFilter, bodyFilter, shapeFilter, *m_impl->tempAllocator)) {
            m_impl->isCrouched = targetCrouch;
        }
    }

    int subSteps = 0;
    while (m_accumulator >= kFixedDt && subSteps < 3) {
        m_accumulator -= kFixedDt;
        ++subSteps;
        m_prevCharPos = m_currCharPos;

        m_impl->character->UpdateGroundVelocity();
        const JPH::Vec3 currentVel = m_impl->character->GetLinearVelocity();
        const JPH::Vec3 groundVel = m_impl->character->GetGroundVelocity();
        const bool grounded = m_impl->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;

        bool jumpedThisStep = false;
        JPH::Vec3 newVel;
        if (grounded) {
            f32 vertY = groundVel.GetY();
            if (m_pendingJump) {
                vertY = 6.4f;
                jumpedThisStep = true;
                m_pendingJump = false;
            }
            if (sliding) {
                newVel = JPH::Vec3(slideVelocity.x, vertY, slideVelocity.z);
            } else {
                newVel = JPH::Vec3(desiredHorizVel.x, vertY, desiredHorizVel.z);
            }
        } else {
            m_pendingJump = false;
            // Preserve gravity and air momentum with subtle air control
            const f32 airAlpha = 1.0f - std::exp(-4.5f * kFixedDt);
            const f32 vx = glm::mix(currentVel.GetX(), desiredHorizVel.x, airAlpha);
            const f32 vz = glm::mix(currentVel.GetZ(), desiredHorizVel.z, airAlpha);
            const f32 vy = currentVel.GetY() - 18.0f * kFixedDt;
            newVel = JPH::Vec3(vx, vy, vz);
        }

        m_impl->character->SetLinearVelocity(newVel);

        // Tuned ExtendedUpdate settings for smooth stair-stepping and slope sliding without snagging
        JPH::CharacterVirtual::ExtendedUpdateSettings extSettings;
        extSettings.mStickToFloorStepDown = jumpedThisStep
            ? JPH::Vec3::sZero()
            : JPH::Vec3(0.0f, -0.45f, 0.0f);
        extSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, 0.42f, 0.0f);
        extSettings.mWalkStairsMinStepForward = 0.02f;
        extSettings.mWalkStairsStepForwardTest = 0.15f;
        extSettings.mWalkStairsCosAngleForwardContact = std::cos(JPH::DegreesToRadians(75.0f));

        m_impl->character->ExtendedUpdate(
            kFixedDt,
            m_impl->physicsSystem->GetGravity(),
            extSettings,
            bpFilter,
            objFilter,
            bodyFilter,
            shapeFilter,
            *m_impl->tempAllocator);

        m_impl->physicsSystem->Update(kFixedDt, 1, m_impl->tempAllocator.get(), m_impl->jobSystem.get());

        const JPH::RVec3 p = m_impl->character->GetPosition();
        m_currCharPos = {static_cast<f32>(p.GetX()), static_cast<f32>(p.GetY()), static_cast<f32>(p.GetZ())};
    }

    // Clamp excess accumulator after max substeps to prevent lag spirals after a frame hitch
    if (subSteps >= 3 && m_accumulator > kFixedDt) {
        m_accumulator = kFixedDt * 0.5f;
    }
}

bool PhysicsWorld::castBulletRay(glm::vec3 origin, glm::vec3 dir, f32 maxDist, RayHitResult& outHit) const {
    outHit = RayHitResult{};
    if (!m_impl->initialized || !m_impl->physicsSystem) {
        return false;
    }

    const glm::vec3 ndir = glm::normalize(dir);
    const JPH::RRayCast ray(
        JPH::RVec3(origin.x, origin.y, origin.z),
        JPH::Vec3(ndir.x * maxDist, ndir.y * maxDist, ndir.z * maxDist));

    JPH::RayCastResult hit;
    const JPH::SpecifiedBroadPhaseLayerFilter bpFilter(BroadPhaseLayers::NON_MOVING);
    const JPH::SpecifiedObjectLayerFilter objFilter(Layers::NON_MOVING);

    if (m_impl->physicsSystem->GetNarrowPhaseQuery().CastRay(ray, hit, bpFilter, objFilter)) {
        const f32 dist = hit.mFraction * maxDist;
        const glm::vec3 pt = origin + ndir * dist;
        glm::vec3 nrm = -ndir;

        JPH::BodyLockRead lock(m_impl->physicsSystem->GetBodyLockInterface(), hit.mBodyID);
        if (lock.Succeeded()) {
            const JPH::Body& body = lock.GetBody();
            const JPH::Vec3 jn = body.GetWorldSpaceSurfaceNormal(
                hit.mSubShapeID2, JPH::RVec3(pt.x, pt.y, pt.z));
            nrm = glm::normalize(glm::vec3(jn.GetX(), jn.GetY(), jn.GetZ()));
        }

        outHit.hit = true;
        outHit.distance = dist;
        outHit.point = pt;
        outHit.normal = nrm;
        m_lastHitDistance = dist;
        return true;
    }

    m_lastHitDistance = maxDist;
    return false;
}

void PhysicsWorld::spawnTracer(glm::vec3 start, glm::vec3 end) noexcept {
    if (m_tracers.size() >= kMaxTracers) {
        // Overwrite oldest slot
        for (size_t i = 1; i < m_tracers.size(); ++i) {
            m_tracers[i - 1] = m_tracers[i];
        }
        m_tracers[m_tracers.size() - 1] = {start, end, 0.09f, 0.09f};
    } else {
        m_tracers.push_back({start, end, 0.09f, 0.09f});
    }
}

void PhysicsWorld::spawnImpactSparks(glm::vec3 point, glm::vec3 normal) noexcept {
    const glm::vec3 up = (std::abs(normal.y) < 0.99f) ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    const glm::vec3 t1 = glm::normalize(glm::cross(up, normal));
    const glm::vec3 t2 = glm::cross(normal, t1);

    for (int s = 0; s < 6; ++s) {
        const f32 r1 = nextRandFloat(m_rngState) * 2.0f - 1.0f;
        const f32 r2 = nextRandFloat(m_rngState) * 2.0f - 1.0f;
        const f32 r3 = 0.5f + nextRandFloat(m_rngState) * 1.4f;
        const glm::vec3 vel = (normal * r3 + t1 * r1 + t2 * r2) * 3.8f;

        if (m_sparks.size() >= kMaxSparks) {
            for (size_t i = 1; i < m_sparks.size(); ++i) {
                m_sparks[i - 1] = m_sparks[i];
            }
            m_sparks[m_sparks.size() - 1] = {point + normal * 0.02f, vel, 0.22f, 0.22f};
        } else {
            m_sparks.push_back({point + normal * 0.02f, vel, 0.22f, 0.22f});
        }
    }
}

void PhysicsWorld::spawnImpactDecal(glm::vec3 point, glm::vec3 normal) noexcept {
    const glm::vec3 n = glm::normalize(normal);
    const glm::vec3 up = (std::abs(n.y) < 0.99f) ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    const glm::vec3 tBase = glm::normalize(glm::cross(up, n));
    const glm::vec3 bBase = glm::cross(n, tBase);
    const f32 ang = nextRandFloat(m_rngState) * 6.2831853f;
    const glm::vec3 tang = tBase * std::cos(ang) + bBase * std::sin(ang);
    const f32 sz = 0.055f + nextRandFloat(m_rngState) * 0.025f;

    BulletDecal d{point + n * 0.008f, n, tang, sz, 14.0f, 14.0f};
    if (m_decals.size() >= kMaxDecals) {
        for (size_t i = 1; i < m_decals.size(); ++i) {
            m_decals[i - 1] = m_decals[i];
        }
        m_decals[m_decals.size() - 1] = d;
    } else {
        m_decals.push_back(d);
    }
}

void PhysicsWorld::spawnMuzzleFlash(glm::vec3 pos, glm::vec3 forward, glm::vec3 right, glm::vec3 up) noexcept {
    const f32 roll = nextRandFloat(m_rngState) * 6.2831853f;
    const f32 sz = 0.13f + nextRandFloat(m_rngState) * 0.06f;
    MuzzleFlashBurst f{pos, glm::normalize(forward), glm::normalize(right), glm::normalize(up), roll, sz, 0.038f, 0.038f};
    if (m_flashes.size() >= kMaxFlashes) {
        for (size_t i = 1; i < m_flashes.size(); ++i) {
            m_flashes[i - 1] = m_flashes[i];
        }
        m_flashes[m_flashes.size() - 1] = f;
    } else {
        m_flashes.push_back(f);
    }
}

void PhysicsWorld::spawnGunSmoke(glm::vec3 pos, glm::vec3 initialVel, f32 initialSize) noexcept {
    const f32 maxLife = 0.85f + nextRandFloat(m_rngState) * 0.55f;
    const glm::vec3 jitter(
        (nextRandFloat(m_rngState) - 0.5f) * 0.18f,
        0.32f + nextRandFloat(m_rngState) * 0.25f,
        (nextRandFloat(m_rngState) - 0.5f) * 0.18f);
    SmokePuff p{pos, initialVel + jitter, initialSize, 0.15f + nextRandFloat(m_rngState) * 0.08f, maxLife, maxLife};
    if (m_smoke.size() >= kMaxSmoke) {
        for (size_t i = 1; i < m_smoke.size(); ++i) {
            m_smoke[i - 1] = m_smoke[i];
        }
        m_smoke[m_smoke.size() - 1] = p;
    } else {
        m_smoke.push_back(p);
    }
}

void PhysicsWorld::spawnEjectedShell(glm::vec3 portPos, glm::vec3 forward, glm::vec3 right, glm::vec3 up) noexcept {
    const f32 spdR = 2.4f + nextRandFloat(m_rngState) * 1.1f;
    const f32 spdU = 1.6f + nextRandFloat(m_rngState) * 0.8f;
    const f32 spdB = 0.45f + nextRandFloat(m_rngState) * 0.65f;
    const glm::vec3 vel = right * spdR + up * spdU - forward * spdB;
    const glm::vec3 ang(
        (nextRandFloat(m_rngState) - 0.5f) * 42.0f,
        (nextRandFloat(m_rngState) - 0.5f) * 48.0f,
        (nextRandFloat(m_rngState) - 0.5f) * 52.0f);

    // Find true local floor height (handles elevated catwalks/ramps/crates without overwriting bullet HUD hit distance)
    f32 floorY = 0.015f;
    const f32 savedHitDist = m_lastHitDistance;
    RayHitResult floorHit;
    if (castBulletRay(portPos + right * 0.35f, glm::vec3(0.0f, -1.0f, 0.0f), 14.0f, floorHit)) {
        floorY = floorHit.point.y + 0.015f;
    }
    m_lastHitDistance = savedHitDist;

    EjectedShell sh{portPos, vel, {0.2f, 0.5f, 0.1f}, ang, 3.2f, floorY, false};
    if (m_shells.size() >= kMaxShells) {
        for (size_t i = 1; i < m_shells.size(); ++i) {
            m_shells[i - 1] = m_shells[i];
        }
        m_shells[m_shells.size() - 1] = sh;
    } else {
        m_shells.push_back(sh);
    }
}

bool PhysicsWorld::consumeShellClinkEvent() noexcept {
    const bool ev = m_shellClinkPending;
    m_shellClinkPending = false;
    return ev;
}

void PhysicsWorld::updateEffects(f32 dt, glm::vec3 cameraPos) noexcept {
    m_effectVertices.clear();
    m_particleVertices.clear();

    auto emitQuad = [&](glm::vec3 a, glm::vec3 b, f32 halfWidth, glm::vec4 col) {
        if (m_effectVertices.size() + 6 > m_effectVertices.capacity()) {
            return;
        }
        const glm::vec3 dir = b - a;
        const f32 len = glm::length(dir);
        if (len < 1e-4f) {
            return;
        }
        const glm::vec3 mid = (a + b) * 0.5f;
        const glm::vec3 viewDir = glm::normalize(cameraPos - mid);
        glm::vec3 side = glm::cross(dir / len, viewDir);
        if (glm::dot(side, side) < 1e-5f) {
            side = glm::vec3(1.0f, 0.0f, 0.0f);
        } else {
            side = glm::normalize(side);
        }
        side *= halfWidth;

        const glm::vec3 v0 = a - side;
        const glm::vec3 v1 = a + side;
        const glm::vec3 v2 = b + side;
        const glm::vec3 v3 = b - side;

        m_effectVertices.push_back({v0, col});
        m_effectVertices.push_back({v1, col});
        m_effectVertices.push_back({v2, col});
        m_effectVertices.push_back({v0, col});
        m_effectVertices.push_back({v2, col});
        m_effectVertices.push_back({v3, col});
    };

    // Update & compact active tracers in-place
    size_t tWrite = 0;
    for (size_t i = 0; i < m_tracers.size(); ++i) {
        TracerEffect& t = m_tracers[i];
        t.life -= dt;
        if (t.life > 0.0f) {
            const f32 alpha = std::clamp(t.life / t.maxLife, 0.0f, 1.0f);
            emitQuad(t.start, t.end, 0.012f * (0.4f + 0.6f * alpha), {1.0f, 0.85f, 0.35f, alpha * 0.9f});
            m_tracers[tWrite++] = t;
        }
    }
    m_tracers.truncate(tWrite);

    // Update sparks
    size_t sWrite = 0;
    for (size_t i = 0; i < m_sparks.size(); ++i) {
        ImpactSpark& sp = m_sparks[i];
        sp.life -= dt;
        if (sp.life > 0.0f) {
            const glm::vec3 prevPos = sp.pos;
            sp.vel.y -= 14.0f * dt;
            sp.pos += sp.vel * dt;
            const f32 alpha = std::clamp(sp.life / sp.maxLife, 0.0f, 1.0f);
            emitQuad(prevPos, sp.pos + sp.vel * 0.012f, 0.018f * alpha, {1.0f, 0.58f, 0.16f, alpha});
            m_sparks[sWrite++] = sp;
        }
    }
    m_sparks.truncate(sWrite);

    // Update layered crossed-quad muzzle flashes (3 additive petal quads per shot, ~38ms)
    size_t fWrite = 0;
    for (size_t i = 0; i < m_flashes.size(); ++i) {
        MuzzleFlashBurst& fl = m_flashes[i];
        fl.life -= dt;
        if (fl.life > 0.0f) {
            const f32 alpha = std::clamp(fl.life / fl.maxLife, 0.0f, 1.0f);
            const f32 len = fl.size * (0.65f + 0.55f * alpha);
            const glm::vec4 coreCol(1.0f, 0.88f, 0.48f, alpha * 0.95f);
            const glm::vec4 petalCol(1.0f, 0.52f, 0.14f, alpha * 0.78f);

            emitQuad(fl.pos, fl.pos + fl.forward * (len * 1.45f), len * 0.24f, coreCol);
            const glm::vec3 d1 = fl.right * std::cos(fl.roll) + fl.up * std::sin(fl.roll);
            const glm::vec3 d2 = fl.right * std::cos(fl.roll + 1.0472f) + fl.up * std::sin(fl.roll + 1.0472f);
            emitQuad(fl.pos - d1 * (len * 0.55f), fl.pos + d1 * (len * 0.55f), len * 0.20f, petalCol);
            emitQuad(fl.pos - d2 * (len * 0.55f), fl.pos + d2 * (len * 0.55f), len * 0.20f, petalCol);
            m_flashes[fWrite++] = fl;
        }
    }
    m_flashes.truncate(fWrite);

    // Update 3D brass shell casings (gravity + bounce + delayed clink audio event)
    size_t shWrite = 0;
    for (size_t i = 0; i < m_shells.size(); ++i) {
        EjectedShell& sh = m_shells[i];
        sh.life -= dt;
        if (sh.life > 0.0f) {
            sh.vel.y -= 18.0f * dt;
            sh.pos += sh.vel * dt;
            sh.rotEuler += sh.angVel * dt;
            if (sh.pos.y <= sh.floorY) {
                sh.pos.y = sh.floorY;
                if (sh.vel.y < -0.5f) {
                    sh.vel.y = -sh.vel.y * 0.42f;
                    sh.vel.x *= 0.65f;
                    sh.vel.z *= 0.65f;
                    sh.angVel *= 0.55f;
                    if (!sh.bounced) {
                        sh.bounced = true;
                        m_shellClinkPending = true;
                    }
                } else {
                    sh.vel = {0.0f, 0.0f, 0.0f};
                    sh.angVel = {0.0f, 0.0f, 0.0f};
                }
            }
            m_shells[shWrite++] = sh;
        }
    }
    m_shells.truncate(shWrite);

    auto emitParticleQuad = [&](glm::vec3 v0, glm::vec3 v1, glm::vec3 v2, glm::vec3 v3, glm::vec4 col, f32 mode) {
        if (m_particleVertices.size() + 6 > m_particleVertices.capacity()) {
            return;
        }
        m_particleVertices.push_back({v0, {0.0f, 0.0f}, col, mode});
        m_particleVertices.push_back({v1, {1.0f, 0.0f}, col, mode});
        m_particleVertices.push_back({v2, {1.0f, 1.0f}, col, mode});
        m_particleVertices.push_back({v0, {0.0f, 0.0f}, col, mode});
        m_particleVertices.push_back({v2, {1.0f, 1.0f}, col, mode});
        m_particleVertices.push_back({v3, {0.0f, 1.0f}, col, mode});
    };

    // Bullet-hole impact decals first (mode = 1)
    size_t dWrite = 0;
    for (size_t i = 0; i < m_decals.size(); ++i) {
        BulletDecal& d = m_decals[i];
        d.life -= dt;
        if (d.life > 0.0f) {
            const f32 alpha = std::clamp(d.life / 2.0f, 0.0f, 1.0f);
            const glm::vec3 bitan = glm::cross(d.normal, d.tangent);
            const glm::vec3 u = d.tangent * d.size;
            const glm::vec3 v = bitan * d.size;
            emitParticleQuad(d.pos - u - v, d.pos + u - v, d.pos + u + v, d.pos - u + v, {0.1f, 0.1f, 0.1f, alpha}, 1.0f);
            m_decals[dWrite++] = d;
        }
    }
    m_decals.truncate(dWrite);

    // Drifting gunsmoke wisps (mode = 0)
    size_t smWrite = 0;
    for (size_t i = 0; i < m_smoke.size(); ++i) {
        SmokePuff& sm = m_smoke[i];
        sm.life -= dt;
        if (sm.life > 0.0f) {
            sm.pos += sm.vel * dt;
            sm.vel.x *= std::exp(-2.2f * dt);
            sm.vel.z *= std::exp(-2.2f * dt);
            sm.size += sm.growth * dt;
            const f32 t = 1.0f - std::clamp(sm.life / sm.maxLife, 0.0f, 1.0f);
            const f32 alpha = (1.0f - t) * (1.0f - t) * 0.34f;
            const glm::vec3 toCam = glm::normalize(cameraPos - sm.pos);
            glm::vec3 r = glm::cross(glm::vec3(0, 1, 0), toCam);
            r = (glm::dot(r, r) < 1e-4f) ? glm::vec3(1, 0, 0) : glm::normalize(r);
            const glm::vec3 u = glm::cross(toCam, r);
            const glm::vec3 rx = r * sm.size;
            const glm::vec3 uy = u * sm.size;
            emitParticleQuad(sm.pos - rx - uy, sm.pos + rx - uy, sm.pos + rx + uy, sm.pos - rx + uy,
                             {0.82f, 0.84f, 0.87f, alpha}, 0.0f);
            m_smoke[smWrite++] = sm;
        }
    }
    m_smoke.truncate(smWrite);
}

glm::vec3 PhysicsWorld::characterPosition() const noexcept {
    if (!m_impl->initialized || !m_impl->character) {
        return {0.0f, 0.0f, 0.0f};
    }
    const f32 alpha = std::clamp(m_accumulator / kFixedDt, 0.0f, 1.0f);
    return glm::mix(m_prevCharPos, m_currCharPos, alpha);
}

glm::vec3 PhysicsWorld::characterVelocity() const noexcept {
    if (!m_impl->initialized || !m_impl->character) {
        return {0.0f, 0.0f, 0.0f};
    }
    const JPH::Vec3 v = m_impl->character->GetLinearVelocity();
    return {v.GetX(), v.GetY(), v.GetZ()};
}

bool PhysicsWorld::isCharacterGrounded() const noexcept {
    if (!m_impl->initialized || !m_impl->character) {
        return true;
    }
    return m_impl->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
}

bool PhysicsWorld::isCharacterCrouched() const noexcept {
    return m_impl && m_impl->isCrouched;
}

u32 PhysicsWorld::bodyCount() const noexcept {
    if (!m_impl->initialized || !m_impl->physicsSystem) {
        return 0;
    }
    return m_impl->physicsSystem->GetNumBodies();
}

} // namespace g68
