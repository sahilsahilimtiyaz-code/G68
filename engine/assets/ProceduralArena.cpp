#include "engine/assets/ProceduralArena.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <limits>

namespace g68 {

namespace {

AABB computeBounds(const Vertex* verts, size_t count) noexcept {
    AABB box;
    box.min[0] = box.min[1] = box.min[2] = std::numeric_limits<f32>::max();
    box.max[0] = box.max[1] = box.max[2] = std::numeric_limits<f32>::lowest();
    for (size_t i = 0; i < count; ++i) {
        const glm::vec3& p = verts[i].pos;
        box.min[0] = std::min(box.min[0], p.x);
        box.min[1] = std::min(box.min[1], p.y);
        box.min[2] = std::min(box.min[2], p.z);
        box.max[0] = std::max(box.max[0], p.x);
        box.max[1] = std::max(box.max[1], p.y);
        box.max[2] = std::max(box.max[2], p.z);
    }
    return box;
}

AABB transformAABB(const AABB& local, const glm::mat4& m) noexcept {
    AABB world;
    world.min[0] = world.min[1] = world.min[2] = std::numeric_limits<f32>::max();
    world.max[0] = world.max[1] = world.max[2] = std::numeric_limits<f32>::lowest();
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner(
            (i & 1) ? local.max[0] : local.min[0],
            (i & 2) ? local.max[1] : local.min[1],
            (i & 4) ? local.max[2] : local.min[2]
        );
        const glm::vec3 tp = glm::vec3(m * glm::vec4(corner, 1.0f));
        world.min[0] = std::min(world.min[0], tp.x);
        world.min[1] = std::min(world.min[1], tp.y);
        world.min[2] = std::min(world.min[2], tp.z);
        world.max[0] = std::max(world.max[0], tp.x);
        world.max[1] = std::max(world.max[1], tp.y);
        world.max[2] = std::max(world.max[2], tp.z);
    }
    return world;
}

u32 appendBoxSubmesh(LoadedSceneData& scene, glm::vec3 halfExtents, f32 uvScale, u32 materialIndex) {
    const u32 baseVertex = static_cast<u32>(scene.vertices.size());
    const u32 firstIndex = static_cast<u32>(scene.indices.size());

    struct FaceDef {
        glm::vec3 n;
        glm::vec3 u;
        glm::vec3 v;
    };
    static constexpr FaceDef kFaces[6] = {
        {{ 0,  0,  1}, { 1,  0,  0}, { 0,  1,  0}},
        {{ 0,  0, -1}, {-1,  0,  0}, { 0,  1,  0}},
        {{ 1,  0,  0}, { 0,  0, -1}, { 0,  1,  0}},
        {{-1,  0,  0}, { 0,  0,  1}, { 0,  1,  0}},
        {{ 0,  1,  0}, { 1,  0,  0}, { 0,  0, -1}},
        {{ 0, -1,  0}, { 1,  0,  0}, { 0,  0,  1}},
    };

    for (const FaceDef& f : kFaces) {
        const u32 faceStart = static_cast<u32>(scene.vertices.size()) - baseVertex;
        const glm::vec3 center = f.n * halfExtents;
        const glm::vec3 du = f.u * halfExtents;
        const glm::vec3 dv = f.v * halfExtents;
        const f32 spanU = glm::length(du) * 2.0f * uvScale;
        const f32 spanV = glm::length(dv) * 2.0f * uvScale;

        const glm::vec3 p0 = center - du - dv;
        const glm::vec3 p1 = center + du - dv;
        const glm::vec3 p2 = center + du + dv;
        const glm::vec3 p3 = center - du + dv;
        const glm::vec4 tangent(glm::normalize(f.u), 1.0f);

        scene.vertices.push_back({p0, f.n, {0.0f, 0.0f}, tangent, {0.5f, 0.5f}});
        scene.vertices.push_back({p1, f.n, {spanU, 0.0f}, tangent, {0.5f, 0.5f}});
        scene.vertices.push_back({p2, f.n, {spanU, spanV}, tangent, {0.5f, 0.5f}});
        scene.vertices.push_back({p3, f.n, {0.0f, spanV}, tangent, {0.5f, 0.5f}});

        scene.indices.push_back(faceStart + 0);
        scene.indices.push_back(faceStart + 1);
        scene.indices.push_back(faceStart + 2);
        scene.indices.push_back(faceStart + 0);
        scene.indices.push_back(faceStart + 2);
        scene.indices.push_back(faceStart + 3);
    }

    MeshSubmesh sub;
    sub.firstIndex = firstIndex;
    sub.indexCount = 36;
    sub.vertexOffset = static_cast<i32>(baseVertex);
    sub.materialIndex = materialIndex;
    sub.localBounds = computeBounds(scene.vertices.data() + baseVertex, 24);
    scene.submeshes.push_back(sub);
    return static_cast<u32>(scene.submeshes.size() - 1);
}

// Builds a ground/floor slab with world-mapped UV1 lightmap coords [0, 1] across [-30, 30]
u32 appendGroundSubmesh(LoadedSceneData& scene, glm::vec3 halfExtents, f32 uvScale, u32 materialIndex) {
    const u32 subIdx = appendBoxSubmesh(scene, halfExtents, uvScale, materialIndex);
    const MeshSubmesh& sub = scene.submeshes[subIdx];
    for (u32 v = 0; v < 24; ++v) {
        Vertex& vert = scene.vertices[static_cast<u32>(sub.vertexOffset) + v];
        vert.uv1 = {
            std::clamp(vert.pos.x / 60.0f + 0.5f, 0.0f, 1.0f),
            std::clamp(vert.pos.z / 60.0f + 0.5f, 0.0f, 1.0f),
        };
    }
    return subIdx;
}

void addWorldInstance(LoadedSceneData& scene, u32 submeshIdx, const glm::mat4& model,
                      bool castsShadow = true, bool useLightmap = true) {
    const MeshSubmesh& sub = scene.submeshes[submeshIdx];
    SceneInstance inst;
    inst.model = model;
    inst.submeshIndex = submeshIdx;
    inst.materialIndex = sub.materialIndex;
    inst.worldBounds = transformAABB(sub.localBounds, model);
    inst.castsShadow = castsShadow;
    inst.useLightmap = useLightmap;
    inst.isViewmodel = false;
    scene.instances.push_back(inst);

    for (u32 i = 0; i + 2 < sub.indexCount; i += 3) {
        const u32 ia = static_cast<u32>(sub.vertexOffset) + scene.indices[sub.firstIndex + i + 0];
        const u32 ib = static_cast<u32>(sub.vertexOffset) + scene.indices[sub.firstIndex + i + 1];
        const u32 ic = static_cast<u32>(sub.vertexOffset) + scene.indices[sub.firstIndex + i + 2];
        scene.collisionTriangles.push_back({
            glm::vec3(model * glm::vec4(scene.vertices[ia].pos, 1.0f)),
            glm::vec3(model * glm::vec4(scene.vertices[ib].pos, 1.0f)),
            glm::vec3(model * glm::vec4(scene.vertices[ic].pos, 1.0f)),
        });
    }
}

} // namespace

void ProceduralArena::buildEnvironment(bool buildFallbackMap,
                                       bool buildFallbackWeapon,
                                       LoadedSceneData& outScene,
                                       i32& outLightmapTexIdx) {
    // Shared default/fallback textures (fixed indices 0..13 when initialized once)
    if (outScene.textures.empty()) {
        outScene.textures.push_back(TextureLoader::makeSolidColor(255, 255, 255, 255, false)); // 0: white
        outScene.textures.push_back(TextureLoader::makeSolidColor(128, 128, 255, 255, false)); // 1: flat normal
        outScene.textures.push_back(TextureLoader::makeSolidColor(0, 0, 0, 255, true));        // 2: black
        outScene.textures.push_back(TextureLoader::makeProceduralLightmap(256));                 // 3: lightmap
        outScene.textures.push_back(TextureLoader::makeConcreteAlbedo(256));                   // 4
        outScene.textures.push_back(TextureLoader::makeConcreteNormal(256));                   // 5
        outScene.textures.push_back(TextureLoader::makeConcreteMR(256, 215, 5));               // 6
        outScene.textures.push_back(TextureLoader::makeGridFloorAlbedo(256));                  // 7
        outScene.textures.push_back(TextureLoader::makeConcreteMR(256, 175, 15));              // 8
        outScene.textures.push_back(TextureLoader::makeMetalCrateAlbedo(256));                 // 9
        outScene.textures.push_back(TextureLoader::makeMetalCrateMR(256));                     // 10
        outScene.textures.push_back(TextureLoader::makeSolidColor(72, 78, 88, 255, true));     // 11: parkerized gunmetal
        outScene.textures.push_back(TextureLoader::makeConcreteMR(64, 74, 232));               // 12: crisp metallic gunmetal roughness=0.29 metallic=0.91
        outScene.textures.push_back(TextureLoader::makeSolidColor(255, 76, 36, 255, true));    // 13
    }

    constexpr u32 whiteTex = 0;
    constexpr u32 flatNormalTex = 1;
    constexpr u32 blackTex = 2;
    constexpr u32 lightmapTex = 3;
    outLightmapTexIdx = static_cast<i32>(lightmapTex);
    constexpr u32 concreteAlbedo = 4;
    constexpr u32 concreteNormal = 5;
    constexpr u32 concreteMR = 6;
    constexpr u32 floorAlbedo = 7;
    constexpr u32 floorMR = 8;
    constexpr u32 crateAlbedo = 9;
    constexpr u32 crateMR = 10;
    constexpr u32 gunAlbedo = 11;
    constexpr u32 gunMR = 12;
    constexpr u32 opticAlbedo = 13;

    auto makeMat = [&](glm::vec4 color, f32 metal, f32 rough, f32 emissiveStr, glm::vec3 emissiveCol,
                       u32 albedo, u32 normal, u32 mr, i32 lm) -> u32 {
        MaterialDesc md;
        md.baseColorFactor = color;
        md.metallicFactor = metal;
        md.roughnessFactor = rough;
        md.emissiveStrength = emissiveStr;
        md.emissiveFactor = emissiveCol;
        md.alphaCutoff = 0.5f;
        md.albedoTexIndex = static_cast<i32>(albedo);
        md.normalTexIndex = static_cast<i32>(normal);
        md.mrTexIndex = static_cast<i32>(mr);
        md.occlusionTexIndex = static_cast<i32>(whiteTex);
        md.emissiveTexIndex = (emissiveStr > 0.0f) ? static_cast<i32>(whiteTex) : static_cast<i32>(blackTex);
        md.lightmapTexIndex = lm;
        outScene.materials.push_back(md);
        return static_cast<u32>(outScene.materials.size() - 1);
    };

    if (buildFallbackMap) {
        const u32 matFloor = makeMat({1, 1, 1, 1}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                     floorAlbedo, concreteNormal, floorMR, outLightmapTexIdx);
        const u32 matConcrete = makeMat({0.96f, 0.95f, 0.92f, 1}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                        concreteAlbedo, concreteNormal, concreteMR, outLightmapTexIdx);
        const u32 matBarrier = makeMat({0.76f, 0.74f, 0.70f, 1}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                       concreteAlbedo, concreteNormal, concreteMR, outLightmapTexIdx);
        const u32 matCrate = makeMat({1, 1, 1, 1}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                     crateAlbedo, flatNormalTex, crateMR, outLightmapTexIdx);

        const u32 subGround   = appendGroundSubmesh(outScene, {48.0f, 0.25f, 48.0f}, 0.25f, matFloor);
        const u32 subTower    = appendBoxSubmesh(outScene, {4.5f, 5.5f, 4.5f}, 0.25f, matConcrete);
        const u32 subWallLong = appendBoxSubmesh(outScene, {12.0f, 3.0f, 0.6f}, 0.25f, matConcrete);
        const u32 subBridge   = appendBoxSubmesh(outScene, {6.0f, 0.4f, 2.4f}, 0.25f, matConcrete);
        const u32 subRamp     = appendBoxSubmesh(outScene, {2.0f, 0.25f, 6.2f}, 0.35f, matConcrete);
        const u32 subBarrier  = appendBoxSubmesh(outScene, {1.4f, 0.65f, 0.35f}, 0.5f, matBarrier);
        const u32 subCrate    = appendBoxSubmesh(outScene, {0.75f, 0.75f, 0.75f}, 0.66f, matCrate);
        const u32 subPillar   = appendBoxSubmesh(outScene, {0.6f, 2.8f, 0.6f}, 0.4f, matConcrete);

        // Ground slab (top at y = 0)
        addWorldInstance(outScene, subGround, glm::translate(glm::mat4(1.0f), {0.0f, -0.25f, 0.0f}), false, true);

        // Perimeter tactical compound walls
        addWorldInstance(outScene, subWallLong, glm::translate(glm::mat4(1.0f), {0.0f, 3.0f, -28.0f}));
        addWorldInstance(outScene, subWallLong, glm::translate(glm::mat4(1.0f), {-24.0f, 3.0f, -28.0f}));
        addWorldInstance(outScene, subWallLong, glm::translate(glm::mat4(1.0f), {24.0f, 3.0f, -28.0f}));
        addWorldInstance(outScene, subWallLong, glm::translate(glm::mat4(1.0f), {0.0f, 3.0f, 28.0f}));
        addWorldInstance(outScene, subWallLong, glm::rotate(glm::translate(glm::mat4(1.0f), {-28.0f, 3.0f, 0.0f}), glm::radians(90.0f), {0, 1, 0}));
        addWorldInstance(outScene, subWallLong, glm::rotate(glm::translate(glm::mat4(1.0f), {28.0f, 3.0f, 0.0f}), glm::radians(90.0f), {0, 1, 0}));

        // Multi-story concrete towers & catwalk bridges + playable access ramps
        addWorldInstance(outScene, subTower, glm::translate(glm::mat4(1.0f), {-14.0f, 5.5f, -14.0f}));
        addWorldInstance(outScene, subTower, glm::translate(glm::mat4(1.0f), {14.0f, 5.5f, -14.0f}));
        addWorldInstance(outScene, subTower, glm::translate(glm::mat4(1.0f), {-15.0f, 5.5f, 12.0f}));
        addWorldInstance(outScene, subTower, glm::translate(glm::mat4(1.0f), {15.0f, 5.5f, 12.0f}));
        addWorldInstance(outScene, subBridge, glm::translate(glm::mat4(1.0f), {0.0f, 4.2f, -14.0f}));
        addWorldInstance(outScene, subBridge, glm::rotate(glm::translate(glm::mat4(1.0f), {-14.5f, 4.2f, -1.0f}), glm::radians(90.0f), {0, 1, 0}));

        // Walkable concrete ramp up to the -14m catwalk bridge (tests Jolt slope/step traversal)
        glm::mat4 rampM = glm::translate(glm::mat4(1.0f), {0.0f, 2.0f, -7.2f});
        rampM = glm::rotate(rampM, glm::radians(-34.0f), {1, 0, 0});
        addWorldInstance(outScene, subRamp, rampM);

        // Mid-lane colonnade pillars
        for (int i = -2; i <= 2; ++i) {
            const f32 z = static_cast<f32>(i) * 7.5f;
            addWorldInstance(outScene, subPillar, glm::translate(glm::mat4(1.0f), {-6.5f, 2.8f, z}));
            addWorldInstance(outScene, subPillar, glm::translate(glm::mat4(1.0f), {6.5f, 2.8f, z}));
        }

        // Cover barriers
        const glm::vec3 barrierPositions[] = {
            {-3.5f, 0.65f, -3.5f}, {3.5f, 0.65f, -3.5f},
            {-8.5f, 0.65f, -8.0f}, {8.5f, 0.65f, -8.0f},
            {-3.2f, 0.65f, 4.0f},  {3.2f, 0.65f, 4.0f},
            {0.0f, 0.65f, -19.0f},
        };
        for (size_t i = 0; i < sizeof(barrierPositions) / sizeof(barrierPositions[0]); ++i) {
            glm::mat4 m = glm::translate(glm::mat4(1.0f), barrierPositions[i]);
            if (i == 2 || i == 3) {
                m = glm::rotate(m, glm::radians(25.0f * (i == 2 ? 1.0f : -1.0f)), {0, 1, 0});
            }
            addWorldInstance(outScene, subBarrier, m);
        }

        // Metallic tactical supply crates
        addWorldInstance(outScene, subCrate, glm::translate(glm::mat4(1.0f), {-4.0f, 0.75f, -13.5f}));
        addWorldInstance(outScene, subCrate, glm::rotate(glm::translate(glm::mat4(1.0f), {-2.4f, 0.75f, -13.2f}), glm::radians(18.0f), {0, 1, 0}));
        addWorldInstance(outScene, subCrate, glm::rotate(glm::translate(glm::mat4(1.0f), {-3.2f, 2.25f, -13.35f}), glm::radians(-10.0f), {0, 1, 0}));
        addWorldInstance(outScene, subCrate, glm::translate(glm::mat4(1.0f), {5.2f, 0.75f, -2.5f}));
        addWorldInstance(outScene, subCrate, glm::rotate(glm::translate(glm::mat4(1.0f), {5.6f, 2.25f, -2.4f}), glm::radians(32.0f), {0, 1, 0}));
        addWorldInstance(outScene, subCrate, glm::translate(glm::mat4(1.0f), {-10.0f, 0.75f, 3.0f}));
        addWorldInstance(outScene, subCrate, glm::translate(glm::mat4(1.0f), {10.5f, 0.75f, 5.5f}));
    }

    if (buildFallbackWeapon) {
        const u32 matGun = makeMat({1, 1, 1, 1}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                   gunAlbedo, flatNormalTex, gunMR, -1);
        const u32 matHandguard = makeMat({1, 1, 1, 1}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                         crateAlbedo, flatNormalTex, crateMR, -1);
        const u32 matOptic = makeMat({1, 1, 1, 1}, 0.2f, 0.2f, 2.2f, {1.0f, 0.35f, 0.12f},
                                     opticAlbedo, flatNormalTex, gunMR, -1);

        struct PartDef {
            glm::vec3 halfExtents;
            glm::mat4 local;
            u32 mat;
            WeaponPartRole role;
        };
        const PartDef parts[5] = {
            {{0.032f, 0.042f, 0.19f}, glm::mat4(1.0f), matGun, WeaponPartRole::Body},
            {{0.022f, 0.024f, 0.16f}, glm::translate(glm::mat4(1.0f), {0.0f, 0.010f, -0.27f}), matHandguard, WeaponPartRole::Body},
            {{0.016f, 0.075f, 0.032f}, glm::rotate(glm::translate(glm::mat4(1.0f), {0.0f, -0.095f, -0.04f}), glm::radians(8.0f), {1.0f, 0.0f, 0.0f}), matGun, WeaponPartRole::Magazine},
            {{0.020f, 0.022f, 0.040f}, glm::translate(glm::mat4(1.0f), {0.0f, 0.058f, 0.02f}), matGun, WeaponPartRole::Body},
            {{0.004f, 0.004f, 0.004f}, glm::translate(glm::mat4(1.0f), {0.0f, 0.062f, 0.02f}), matOptic, WeaponPartRole::Body},
        };

        for (const PartDef& p : parts) {
            const u32 subIdx = appendBoxSubmesh(outScene, p.halfExtents, 1.0f, p.mat);
            SceneInstance inst;
            inst.model = p.local;
            inst.submeshIndex = subIdx;
            inst.materialIndex = p.mat;
            inst.worldBounds = outScene.submeshes[subIdx].localBounds;
            inst.castsShadow = false;
            inst.useLightmap = false;
            inst.isViewmodel = true;
            inst.partRole = p.role;
            outScene.viewmodelParts.push_back(inst);
        }
    }

    // Build shared 3D brass shell casing cylinder submesh once for shell ejection FX
    if (!outScene.hasShellMesh) {
        const u32 matBrass = makeMat({0.88f, 0.66f, 0.18f, 1.0f}, 0.96f, 0.20f, 0.0f, {0, 0, 0},
                                     whiteTex, flatNormalTex, whiteTex, -1);
        const u32 baseVertex = static_cast<u32>(outScene.vertices.size());
        const u32 firstIndex = static_cast<u32>(outScene.indices.size());
        constexpr u32 kSegs = 8;
        constexpr f32 kRadius = 0.0052f;
        constexpr f32 kHalfLen = 0.022f;
        for (u32 s = 0; s < kSegs; ++s) {
            const f32 a0 = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 6.2831853f;
            const f32 a1 = (static_cast<f32>(s + 1) / static_cast<f32>(kSegs)) * 6.2831853f;
            const glm::vec3 n0 = glm::normalize(glm::vec3(std::cos(a0), std::sin(a0), 0.0f));
            const glm::vec3 n1 = glm::normalize(glm::vec3(std::cos(a1), std::sin(a1), 0.0f));
            const glm::vec4 t{0.0f, 0.0f, 1.0f, 1.0f};
            const u32 vBase = static_cast<u32>(outScene.vertices.size()) - baseVertex;
            outScene.vertices.push_back({{n0.x * kRadius, n0.y * kRadius, -kHalfLen}, n0, {0, 0}, t, {0, 0}});
            outScene.vertices.push_back({{n1.x * kRadius, n1.y * kRadius, -kHalfLen}, n1, {1, 0}, t, {0, 0}});
            outScene.vertices.push_back({{n1.x * kRadius, n1.y * kRadius,  kHalfLen}, n1, {1, 1}, t, {0, 0}});
            outScene.vertices.push_back({{n0.x * kRadius, n0.y * kRadius,  kHalfLen}, n0, {0, 1}, t, {0, 0}});
            outScene.indices.push_back(vBase + 0);
            outScene.indices.push_back(vBase + 1);
            outScene.indices.push_back(vBase + 2);
            outScene.indices.push_back(vBase + 0);
            outScene.indices.push_back(vBase + 2);
            outScene.indices.push_back(vBase + 3);
        }
        MeshSubmesh sub;
        sub.firstIndex = firstIndex;
        sub.indexCount = kSegs * 6;
        sub.vertexOffset = static_cast<i32>(baseVertex);
        sub.materialIndex = matBrass;
        sub.localBounds = computeBounds(outScene.vertices.data() + baseVertex, kSegs * 4);
        outScene.submeshes.push_back(sub);
        outScene.shellSubmeshIndex = static_cast<u32>(outScene.submeshes.size() - 1);
        outScene.shellMaterialIndex = matBrass;
        outScene.hasShellMesh = true;
    }
}

} // namespace g68
