#include "engine/assets/ProceduralArena.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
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

// Appends a smooth-shaded tapered limb/capsule segment (p0 -> p1 with elliptical radii rx/ry)
// directly into an open vertex/index span for organic gloved fingers, palms, and forearms.
void appendTaperedLimbVerts(LoadedSceneData& scene, u32 baseVertex,
                            glm::vec3 p0, glm::vec3 p1,
                            glm::vec2 r0, glm::vec2 r1, u32 segs = 10) {
    const glm::vec3 axis = p1 - p0;
    const f32 len = glm::length(axis);
    if (len < 1e-5f) {
        return;
    }
    const glm::vec3 dir = axis / len;
    const glm::vec3 ref = (std::abs(dir.y) < 0.92f) ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 right = glm::normalize(glm::cross(ref, dir));
    const glm::vec3 up = glm::normalize(glm::cross(dir, right));

    const u32 ringStart = static_cast<u32>(scene.vertices.size()) - baseVertex;
    constexpr f32 kTwoPi = 6.283185307f;

    for (u32 s = 0; s <= segs; ++s) {
        const f32 u = static_cast<f32>(s) / static_cast<f32>(segs);
        const f32 ang = u * kTwoPi;
        const f32 ca = std::cos(ang);
        const f32 sa = std::sin(ang);

        const glm::vec3 n = glm::normalize(right * (ca / std::max(r0.x, 1e-4f)) + up * (sa / std::max(r0.y, 1e-4f)));
        const glm::vec4 tan(dir, 1.0f);

        const glm::vec3 v0 = p0 + right * (ca * r0.x) + up * (sa * r0.y);
        const glm::vec3 v1 = p1 + right * (ca * r1.x) + up * (sa * r1.y);
        scene.vertices.push_back({v0, n, {u, 0.0f}, tan, {0.5f, 0.5f}});
        scene.vertices.push_back({v1, n, {u, len * 4.0f}, tan, {0.5f, 0.5f}});
    }

    for (u32 s = 0; s < segs; ++s) {
        const u32 i0 = ringStart + s * 2;
        const u32 i1 = i0 + 1;
        const u32 i2 = i0 + 2;
        const u32 i3 = i0 + 3;
        scene.indices.push_back(i0);
        scene.indices.push_back(i2);
        scene.indices.push_back(i3);
        scene.indices.push_back(i0);
        scene.indices.push_back(i3);
        scene.indices.push_back(i1);
    }

    // End caps
    const u32 cap0Center = static_cast<u32>(scene.vertices.size()) - baseVertex;
    scene.vertices.push_back({p0 - dir * (std::min(r0.x, r0.y) * 0.35f), -dir, {0.5f, 0.5f}, {right, 1.0f}, {0.5f, 0.5f}});
    const u32 cap1Center = static_cast<u32>(scene.vertices.size()) - baseVertex;
    scene.vertices.push_back({p1 + dir * (std::min(r1.x, r1.y) * 0.35f), dir, {0.5f, 0.5f}, {right, 1.0f}, {0.5f, 0.5f}});

    for (u32 s = 0; s < segs; ++s) {
        const u32 i0 = ringStart + s * 2;
        const u32 i2 = i0 + 2;
        scene.indices.push_back(cap0Center);
        scene.indices.push_back(i2);
        scene.indices.push_back(i0);

        scene.indices.push_back(cap1Center);
        scene.indices.push_back(i0 + 1);
        scene.indices.push_back(i2 + 1);
    }
}

void addViewmodelBox(LoadedSceneData& scene, glm::vec3 center, glm::vec3 halfExtents,
                     u32 materialIndex, WeaponPartRole role, glm::mat4 extraRot = glm::mat4(1.0f)) {
    const u32 subIdx = appendBoxSubmesh(scene, halfExtents, 1.0f, materialIndex);
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), center) * extraRot;
    SceneInstance inst;
    inst.model = model;
    inst.submeshIndex = subIdx;
    inst.materialIndex = materialIndex;
    inst.worldBounds = transformAABB(scene.submeshes[subIdx].localBounds, model);
    inst.castsShadow = false;
    inst.useLightmap = false;
    inst.isViewmodel = true;
    inst.partRole = role;
    scene.viewmodelParts.push_back(inst);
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
                      bool castsShadow = true, bool useLightmap = true, bool addCollision = true) {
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

    if (addCollision) {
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
        outScene.textures.push_back(TextureLoader::makeProceduralLightmap(256));                 // 3: lightmap (UNORM)
        outScene.textures.push_back(TextureLoader::makeConcreteAlbedo(256));                   // 4
        outScene.textures.push_back(TextureLoader::makeConcreteNormal(256));                   // 5
        outScene.textures.push_back(TextureLoader::makeConcreteMR(256, 212, 6));               // 6
        outScene.textures.push_back(TextureLoader::makeGridFloorAlbedo(256));                  // 7: weathered urban asphalt
        outScene.textures.push_back(TextureLoader::makeConcreteMR(256, 198, 10));              // 8: asphalt roughness
        outScene.textures.push_back(TextureLoader::makeMetalCrateAlbedo(256));                 // 9
        outScene.textures.push_back(TextureLoader::makeMetalCrateMR(256));                     // 10
        outScene.textures.push_back(TextureLoader::makeSolidColor(115, 122, 134, 255, true));  // 11: anodized gunmetal
        outScene.textures.push_back(TextureLoader::makeConcreteMR(64, 122, 212));              // 12: matte gunmetal rough=0.48 metal=0.83
        outScene.textures.push_back(TextureLoader::makeSolidColor(255, 64, 48, 255, true));    // 13: optic reticle red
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

    auto makeMat = [&](glm::vec4 color, f32 metal, f32 rough, f32 emissiveStr, glm::vec3 emissiveCol,
                       u32 albedo, u32 normal, u32 mr, i32 lm,
                       u32 surfaceClass = 0, f32 detailStr = 0.0f, f32 edgeWear = 0.0f, f32 grainScale = 220.0f) -> u32 {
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
        md.surfaceClass = surfaceClass;
        md.detailStrength = detailStr;
        md.edgeWear = edgeWear;
        md.grainScale = grainScale;
        outScene.materials.push_back(md);
        return static_cast<u32>(outScene.materials.size() - 1);
    };

    if (buildFallbackMap) {
        const u32 matFloor = makeMat({1.0f, 1.0f, 1.0f, 1.0f}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                     floorAlbedo, concreteNormal, floorMR, outLightmapTexIdx);
        const u32 matConcrete = makeMat({0.95f, 0.93f, 0.89f, 1.0f}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                        concreteAlbedo, concreteNormal, concreteMR, outLightmapTexIdx);
        const u32 matPlinth = makeMat({0.58f, 0.57f, 0.55f, 1.0f}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                      concreteAlbedo, concreteNormal, concreteMR, outLightmapTexIdx);
        const u32 matBarrier = makeMat({0.80f, 0.77f, 0.72f, 1.0f}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                       concreteAlbedo, concreteNormal, concreteMR, outLightmapTexIdx);
        const u32 matCrate = makeMat({1.0f, 1.0f, 1.0f, 1.0f}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                     crateAlbedo, flatNormalTex, crateMR, outLightmapTexIdx);
        const u32 matDarkSteel = makeMat({0.19f, 0.21f, 0.24f, 1.0f}, 0.78f, 0.44f, 0.0f, {0, 0, 0},
                                         whiteTex, flatNormalTex, whiteTex, outLightmapTexIdx);
        const u32 matWindowGlass = makeMat({0.06f, 0.09f, 0.12f, 1.0f}, 0.14f, 0.14f, 0.0f, {0, 0, 0},
                                           whiteTex, flatNormalTex, whiteTex, -1);
        const u32 matHazardTrim = makeMat({0.66f, 0.45f, 0.14f, 1.0f}, 0.15f, 0.65f, 0.0f, {0, 0, 0},
                                          whiteTex, flatNormalTex, whiteTex, outLightmapTexIdx);

        const u32 subGround     = appendGroundSubmesh(outScene, {48.0f, 0.25f, 48.0f}, 0.25f, matFloor);
        const u32 subTower      = appendBoxSubmesh(outScene, {4.5f, 5.5f, 4.5f}, 0.25f, matConcrete);
        const u32 subTowerCap   = appendBoxSubmesh(outScene, {4.75f, 0.35f, 4.75f}, 0.25f, matDarkSteel);
        const u32 subTowerBase  = appendBoxSubmesh(outScene, {4.72f, 0.65f, 4.72f}, 0.25f, matPlinth);
        const u32 subWindowBand = appendBoxSubmesh(outScene, {3.4f, 0.85f, 4.58f}, 0.25f, matWindowGlass);
        const u32 subWallLong   = appendBoxSubmesh(outScene, {12.0f, 3.0f, 0.6f}, 0.25f, matConcrete);
        const u32 subWallCoping = appendBoxSubmesh(outScene, {12.05f, 0.18f, 0.74f}, 0.25f, matDarkSteel);
        const u32 subBridge     = appendBoxSubmesh(outScene, {6.0f, 0.4f, 2.4f}, 0.25f, matConcrete);
        const u32 subBridgeRail = appendBoxSubmesh(outScene, {6.0f, 0.12f, 0.12f}, 0.25f, matHazardTrim);
        const u32 subRamp       = appendBoxSubmesh(outScene, {2.0f, 0.25f, 6.2f}, 0.35f, matConcrete);
        const u32 subBarrier    = appendBoxSubmesh(outScene, {1.4f, 0.65f, 0.35f}, 0.5f, matBarrier);
        const u32 subCrate      = appendBoxSubmesh(outScene, {0.75f, 0.75f, 0.75f}, 0.66f, matCrate);
        const u32 subPillar     = appendBoxSubmesh(outScene, {0.6f, 2.8f, 0.6f}, 0.4f, matConcrete);
        const u32 subPillarBase = appendBoxSubmesh(outScene, {0.74f, 0.32f, 0.74f}, 0.4f, matPlinth);

        // Ground slab (top at y = 0)
        addWorldInstance(outScene, subGround, glm::translate(glm::mat4(1.0f), {0.0f, -0.25f, 0.0f}), false, true, true);

        // Perimeter tactical compound walls + dark steel roof coping
        const glm::mat4 wallTransforms[] = {
            glm::translate(glm::mat4(1.0f), {0.0f, 3.0f, -28.0f}),
            glm::translate(glm::mat4(1.0f), {-24.0f, 3.0f, -28.0f}),
            glm::translate(glm::mat4(1.0f), {24.0f, 3.0f, -28.0f}),
            glm::translate(glm::mat4(1.0f), {0.0f, 3.0f, 28.0f}),
            glm::rotate(glm::translate(glm::mat4(1.0f), {-28.0f, 3.0f, 0.0f}), glm::radians(90.0f), {0, 1, 0}),
            glm::rotate(glm::translate(glm::mat4(1.0f), {28.0f, 3.0f, 0.0f}), glm::radians(90.0f), {0, 1, 0}),
        };
        for (const glm::mat4& wm : wallTransforms) {
            addWorldInstance(outScene, subWallLong, wm, true, true, true);
            addWorldInstance(outScene, subWallCoping, wm * glm::translate(glm::mat4(1.0f), {0.0f, 3.12f, 0.0f}), false, true, false);
        }

        // Multi-story concrete towers with plinth bases, recessed dark window bands, and rooftop steel parapets
        const glm::vec3 towerPositions[] = {
            {-14.0f, 5.5f, -14.0f},
            { 14.0f, 5.5f, -14.0f},
            {-15.0f, 5.5f,  12.0f},
            { 15.0f, 5.5f,  12.0f},
        };
        for (const glm::vec3& tp : towerPositions) {
            addWorldInstance(outScene, subTower, glm::translate(glm::mat4(1.0f), tp), true, true, true);
            addWorldInstance(outScene, subTowerBase, glm::translate(glm::mat4(1.0f), {tp.x, 0.65f, tp.z}), false, true, false);
            addWorldInstance(outScene, subTowerCap, glm::translate(glm::mat4(1.0f), {tp.x, 11.15f, tp.z}), true, true, false);
            // Two stories of dark tinted horizontal architectural window bands
            for (const f32 wy : {4.2f, 8.2f}) {
                addWorldInstance(outScene, subWindowBand, glm::translate(glm::mat4(1.0f), {tp.x, wy, tp.z}), false, false, false);
                addWorldInstance(outScene, subWindowBand,
                                 glm::rotate(glm::translate(glm::mat4(1.0f), {tp.x, wy, tp.z}), glm::radians(90.0f), {0, 1, 0}),
                                 false, false, false);
            }
        }

        // Elevated tactical catwalk bridges + ochre hazard curb trim
        const glm::mat4 bridgeA = glm::translate(glm::mat4(1.0f), {0.0f, 4.2f, -14.0f});
        const glm::mat4 bridgeB = glm::rotate(glm::translate(glm::mat4(1.0f), {-14.5f, 4.2f, -1.0f}), glm::radians(90.0f), {0, 1, 0});
        addWorldInstance(outScene, subBridge, bridgeA, true, true, true);
        addWorldInstance(outScene, subBridge, bridgeB, true, true, true);
        for (const glm::mat4& bm : {bridgeA, bridgeB}) {
            addWorldInstance(outScene, subBridgeRail, bm * glm::translate(glm::mat4(1.0f), {0.0f, 0.45f, 2.35f}), false, true, false);
            addWorldInstance(outScene, subBridgeRail, bm * glm::translate(glm::mat4(1.0f), {0.0f, 0.45f, -2.35f}), false, true, false);
        }

        // Walkable concrete ramp up to the -14m catwalk bridge (tests Jolt slope/step traversal)
        glm::mat4 rampM = glm::translate(glm::mat4(1.0f), {0.0f, 2.0f, -7.2f});
        rampM = glm::rotate(rampM, glm::radians(-34.0f), {1, 0, 0});
        addWorldInstance(outScene, subRamp, rampM, true, true, true);

        // Mid-lane colonnade pillars with concrete plinth bases
        for (int i = -2; i <= 2; ++i) {
            const f32 z = static_cast<f32>(i) * 7.5f;
            addWorldInstance(outScene, subPillar, glm::translate(glm::mat4(1.0f), {-6.5f, 2.8f, z}), true, true, true);
            addWorldInstance(outScene, subPillar, glm::translate(glm::mat4(1.0f), { 6.5f, 2.8f, z}), true, true, true);
            addWorldInstance(outScene, subPillarBase, glm::translate(glm::mat4(1.0f), {-6.5f, 0.32f, z}), false, true, false);
            addWorldInstance(outScene, subPillarBase, glm::translate(glm::mat4(1.0f), { 6.5f, 0.32f, z}), false, true, false);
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
            addWorldInstance(outScene, subBarrier, m, true, true, true);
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
        const u32 matGun = makeMat({1.0f, 1.0f, 1.0f, 1.0f}, 1.0f, 1.0f, 0.0f, {0, 0, 0},
                                   gunAlbedo, flatNormalTex, gunMR, -1, 1u, 0.90f, 0.68f, 230.0f);
        const u32 matHandguard = makeMat({0.08f, 0.085f, 0.092f, 1.0f}, 0.08f, 0.66f, 0.0f, {0, 0, 0},
                                         whiteTex, flatNormalTex, whiteTex, -1, 2u, 0.85f, 0.28f, 290.0f);

        struct PartDef {
            glm::vec3 halfExtents;
            glm::mat4 local;
            u32 mat;
            WeaponPartRole role;
        };
        const PartDef parts[3] = {
            {{0.028f, 0.040f, 0.19f}, glm::mat4(1.0f), matGun, WeaponPartRole::Body},
            {{0.022f, 0.024f, 0.16f}, glm::translate(glm::mat4(1.0f), {0.0f, 0.010f, -0.27f}), matHandguard, WeaponPartRole::Body},
            {{0.015f, 0.075f, 0.032f}, glm::rotate(glm::translate(glm::mat4(1.0f), {0.0f, -0.095f, -0.04f}), glm::radians(8.0f), {1.0f, 0.0f, 0.0f}), matHandguard, WeaponPartRole::Magazine},
        };

        for (const PartDef& p : parts) {
            const u32 subIdx = appendBoxSubmesh(outScene, p.halfExtents, 1.0f, p.mat);
            SceneInstance inst;
            inst.model = p.local;
            inst.submeshIndex = subIdx;
            inst.materialIndex = p.mat;
            inst.worldBounds = transformAABB(outScene.submeshes[subIdx].localBounds, p.local);
            inst.castsShadow = false;
            inst.useLightmap = false;
            inst.isViewmodel = true;
            inst.partRole = p.role;
            outScene.viewmodelParts.push_back(inst);
        }

        outScene.weaponOpticMountLocalPos = {0.0f, 0.040f, -0.02f};
        outScene.weaponRightHandAnchor = {0.0f, -0.055f, 0.06f};
        outScene.weaponLeftHandAnchor = {0.0f, -0.014f, -0.26f};
        outScene.weaponMagAnchor = {0.0f, -0.095f, -0.04f};
        outScene.weaponChargingHandleAnchor = {0.0f, 0.036f, 0.12f};
        outScene.hasWeaponOpticMount = true;
    }

    // Build shared 3D brass shell casing cylinder submesh once for shell ejection FX
    if (!outScene.hasShellMesh) {
        const u32 matBrass = makeMat({0.88f, 0.66f, 0.22f, 1.0f}, 0.94f, 0.24f, 0.0f, {0, 0, 0},
                                     whiteTex, flatNormalTex, whiteTex, -1, 5u, 0.35f, 0.18f, 280.0f);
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

void ProceduralArena::buildWeaponAttachments(LoadedSceneData& outScene) {
    if (outScene.viewmodelParts.empty() || outScene.textures.size() < 3) {
        return;
    }

    constexpr i32 whiteTex = 0;
    constexpr i32 flatNormalTex = 1;
    constexpr i32 blackTex = 2;

    auto makeAttachMat = [&](glm::vec4 color, f32 metal, f32 rough, f32 emissiveStr, glm::vec3 emissiveCol,
                             u32 surfaceClass, f32 detailStr, f32 edgeWear, f32 grainScale) -> u32 {
        MaterialDesc md;
        md.baseColorFactor = color;
        md.metallicFactor = metal;
        md.roughnessFactor = rough;
        md.emissiveStrength = emissiveStr;
        md.emissiveFactor = emissiveCol;
        md.alphaCutoff = 0.5f;
        md.albedoTexIndex = whiteTex;
        md.normalTexIndex = flatNormalTex;
        md.mrTexIndex = whiteTex;
        md.occlusionTexIndex = whiteTex;
        md.emissiveTexIndex = (emissiveStr > 0.0f) ? whiteTex : blackTex;
        md.lightmapTexIndex = -1;
        md.surfaceClass = surfaceClass;
        md.detailStrength = detailStr;
        md.edgeWear = edgeWear;
        md.grainScale = grainScale;
        outScene.materials.push_back(md);
        return static_cast<u32>(outScene.materials.size() - 1);
    };

    const u32 matOpticMetal = makeAttachMat({0.145f, 0.155f, 0.175f, 1.0f}, 0.84f, 0.46f, 0.0f, {0, 0, 0},
                                            1u, 0.90f, 0.72f, 250.0f);
    const u32 matOpticPolymer = makeAttachMat({0.062f, 0.066f, 0.072f, 1.0f}, 0.06f, 0.64f, 0.0f, {0, 0, 0},
                                              2u, 0.80f, 0.25f, 300.0f);
    const u32 matReticleRed = makeAttachMat({1.0f, 0.10f, 0.06f, 1.0f}, 0.0f, 0.1f, 8.5f, {1.0f, 0.09f, 0.05f},
                                            4u, 0.0f, 0.0f, 1.0f);
    const u32 matGloveLeather = makeAttachMat({0.115f, 0.120f, 0.114f, 1.0f}, 0.02f, 0.78f, 0.0f, {0, 0, 0},
                                              3u, 0.92f, 0.24f, 320.0f);
    const u32 matGloveArmor = makeAttachMat({0.055f, 0.058f, 0.064f, 1.0f}, 0.10f, 0.50f, 0.0f, {0, 0, 0},
                                            2u, 0.78f, 0.35f, 290.0f);
    const u32 matSleeve = makeAttachMat({0.140f, 0.155f, 0.130f, 1.0f}, 0.0f, 0.86f, 0.0f, {0, 0, 0},
                                        3u, 0.96f, 0.14f, 230.0f);
    const u32 matWatchDial = makeAttachMat({0.20f, 0.95f, 0.55f, 1.0f}, 0.0f, 0.2f, 1.8f, {0.22f, 0.95f, 0.52f},
                                           4u, 0.0f, 0.0f, 1.0f);

    // -------------------------------------------------------------------------
    // 1. Tactical Holographic / EOTech-Style Red-Dot Optic Housing + Reticle
    // -------------------------------------------------------------------------
    if (outScene.hasWeaponOpticMount) {
        const glm::vec3 M = outScene.weaponOpticMountLocalPos;

        // Quick-detach Picatinny rail clamp base
        addViewmodelBox(outScene, M + glm::vec3(0.0f, 0.0055f, -0.004f), {0.0145f, 0.0055f, 0.036f},
                        matOpticMetal, WeaponPartRole::Body);
        // Side QD lever block on left
        addViewmodelBox(outScene, M + glm::vec3(-0.0165f, 0.0055f, -0.002f), {0.0030f, 0.0040f, 0.015f},
                        matOpticPolymer, WeaponPartRole::Body);
        // Forward CR123 battery/laser emitter compartment
        addViewmodelBox(outScene, M + glm::vec3(0.0f, 0.0145f, -0.028f), {0.0165f, 0.0075f, 0.016f},
                        matOpticPolymer, WeaponPartRole::Body);
        // Lower optical deck bezel
        addViewmodelBox(outScene, M + glm::vec3(0.0f, 0.0125f, 0.004f), {0.0175f, 0.0028f, 0.022f},
                        matOpticMetal, WeaponPartRole::Body);
        // Left & right open-window protective hood walls (wide unobstructed 31mm x 28mm sight window)
        addViewmodelBox(outScene, M + glm::vec3(-0.0175f, 0.0295f, 0.004f), {0.0022f, 0.0160f, 0.021f},
                        matOpticMetal, WeaponPartRole::Body);
        addViewmodelBox(outScene, M + glm::vec3( 0.0175f, 0.0295f, 0.004f), {0.0022f, 0.0160f, 0.021f},
                        matOpticMetal, WeaponPartRole::Body);
        // Top protective hood canopy
        addViewmodelBox(outScene, M + glm::vec3(0.0f, 0.0468f, 0.004f), {0.0196f, 0.0022f, 0.021f},
                        matOpticMetal, WeaponPartRole::Body);
        // Right-side windage & elevation adjustment drums
        addViewmodelBox(outScene, M + glm::vec3(0.0195f, 0.0185f, -0.008f), {0.0028f, 0.0038f, 0.0038f},
                        matOpticPolymer, WeaponPartRole::Body);
        addViewmodelBox(outScene, M + glm::vec3(0.0195f, 0.0185f,  0.006f), {0.0028f, 0.0038f, 0.0038f},
                        matOpticPolymer, WeaponPartRole::Body);

        // Unlit glowing holographic red-dot reticle suspended dead-center inside the open window
        const glm::vec3 R = M + glm::vec3(0.0f, 0.0295f, 0.004f);
        // Crisp 1-MOA center red dot
        addViewmodelBox(outScene, R, {0.00062f, 0.00062f, 0.00045f}, matReticleRed, WeaponPartRole::Body);
        // 4 subtle EOTech cardinal reticle ticks framing the dot
        constexpr f32 kTickOff = 0.0054f;
        constexpr f32 kTickHalfLen = 0.0014f;
        constexpr f32 kTickThick = 0.00038f;
        addViewmodelBox(outScene, R + glm::vec3(-kTickOff, 0.0f, 0.0f), {kTickHalfLen, kTickThick, 0.0004f}, matReticleRed, WeaponPartRole::Body);
        addViewmodelBox(outScene, R + glm::vec3( kTickOff, 0.0f, 0.0f), {kTickHalfLen, kTickThick, 0.0004f}, matReticleRed, WeaponPartRole::Body);
        addViewmodelBox(outScene, R + glm::vec3(0.0f,  kTickOff, 0.0f), {kTickThick, kTickHalfLen, 0.0004f}, matReticleRed, WeaponPartRole::Body);
        addViewmodelBox(outScene, R + glm::vec3(0.0f, -kTickOff, 0.0f), {kTickThick, kTickHalfLen, 0.0004f}, matReticleRed, WeaponPartRole::Body);

        // Align ADS pose mathematically so R projects onto exact screen center (0, 0) at 23.5cm eye relief
        constexpr f32 kTargetOpticCamZ = -0.235f;
        outScene.weaponAdsPose = {-R.x, -R.y, kTargetOpticCamZ - R.z};
        outScene.hasCustomAdsPose = true;
    }

    // -------------------------------------------------------------------------
    // 2. Sculpted First-Person Tactical Gloved Hands & Combat Forearms
    // -------------------------------------------------------------------------
    auto buildLimbBatch = [&](u32 materialIndex, WeaponPartRole role, auto&& emitter) {
        const u32 baseVertex = static_cast<u32>(outScene.vertices.size());
        const u32 firstIndex = static_cast<u32>(outScene.indices.size());
        emitter(baseVertex);
        const u32 addedVerts = static_cast<u32>(outScene.vertices.size()) - baseVertex;
        const u32 addedIndices = static_cast<u32>(outScene.indices.size()) - firstIndex;
        if (addedVerts == 0 || addedIndices == 0) {
            return;
        }
        MeshSubmesh sub;
        sub.firstIndex = firstIndex;
        sub.indexCount = addedIndices;
        sub.vertexOffset = static_cast<i32>(baseVertex);
        sub.materialIndex = materialIndex;
        sub.localBounds = computeBounds(outScene.vertices.data() + baseVertex, addedVerts);
        const u32 subIdx = static_cast<u32>(outScene.submeshes.size());
        outScene.submeshes.push_back(sub);

        SceneInstance inst;
        inst.model = glm::mat4(1.0f);
        inst.submeshIndex = subIdx;
        inst.materialIndex = materialIndex;
        inst.worldBounds = sub.localBounds;
        inst.castsShadow = false;
        inst.useLightmap = false;
        inst.isViewmodel = true;
        inst.partRole = role;
        outScene.viewmodelParts.push_back(inst);
    };

    // Right hand & forearm (anchored to pistol grip behind trigger)
    {
        const glm::vec3 RG = outScene.weaponRightHandAnchor;
        const glm::vec3 rWrist = RG + glm::vec3(0.032f, -0.022f, 0.068f);
        const glm::vec3 rElbow = RG + glm::vec3(0.145f, -0.145f, 0.340f);

        buildLimbBatch(matGloveLeather, WeaponPartRole::RightHand, [&](u32 bv) {
            // Palm wrapping pistol grip backstrap
            appendTaperedLimbVerts(outScene, bv, rWrist, RG + glm::vec3(0.018f, 0.008f, -0.012f), {0.028f, 0.024f}, {0.024f, 0.028f}, 10);
            // Trigger finger extending cleanly along trigger guard
            appendTaperedLimbVerts(outScene, bv, RG + glm::vec3(0.024f, 0.018f, -0.006f), RG + glm::vec3(0.014f, 0.022f, -0.044f), {0.009f, 0.009f}, {0.0075f, 0.0075f}, 8);
            // 3 curled fingers gripping pistol grip
            for (int f = 0; f < 3; ++f) {
                const f32 dy = -0.002f - static_cast<f32>(f) * 0.017f;
                const f32 dz = -0.008f + static_cast<f32>(f) * 0.006f;
                const glm::vec3 knuckle = RG + glm::vec3(0.024f, dy, dz);
                const glm::vec3 mid = RG + glm::vec3(0.006f, dy - 0.004f, dz - 0.024f);
                const glm::vec3 tip = RG + glm::vec3(-0.016f, dy - 0.006f, dz - 0.012f);
                appendTaperedLimbVerts(outScene, bv, knuckle, mid, {0.0085f, 0.0080f}, {0.0078f, 0.0075f}, 8);
                appendTaperedLimbVerts(outScene, bv, mid, tip, {0.0078f, 0.0075f}, {0.0070f, 0.0068f}, 8);
            }
            // Thumb anchored high along left/rear receiver tang
            appendTaperedLimbVerts(outScene, bv, RG + glm::vec3(0.004f, 0.016f, 0.022f), RG + glm::vec3(-0.022f, 0.024f, -0.014f), {0.011f, 0.010f}, {0.0085f, 0.0085f}, 8);
        });

        // Molded knuckle armor + wrist velcro strap
        buildLimbBatch(matGloveArmor, WeaponPartRole::RightHand, [&](u32 bv) {
            appendTaperedLimbVerts(outScene, bv, RG + glm::vec3(0.029f, 0.016f, 0.002f), RG + glm::vec3(0.027f, -0.032f, 0.014f), {0.009f, 0.012f}, {0.008f, 0.011f}, 8);
            appendTaperedLimbVerts(outScene, bv, rWrist + glm::vec3(0.002f, -0.002f, 0.005f), rWrist + glm::vec3(0.012f, -0.010f, 0.032f), {0.031f, 0.027f}, {0.032f, 0.028f}, 10);
        });

        // Combat jacket sleeve forearm
        buildLimbBatch(matSleeve, WeaponPartRole::RightHand, [&](u32 bv) {
            appendTaperedLimbVerts(outScene, bv, rWrist + glm::vec3(0.010f, -0.008f, 0.026f), rElbow, {0.035f, 0.032f}, {0.046f, 0.044f}, 10);
        });
    }

    // Left support hand & forearm (C-clamp grip under/around handguard; animates cleanly during reload)
    {
        const glm::vec3 LG = outScene.weaponLeftHandAnchor;
        const glm::vec3 lWrist = LG + glm::vec3(-0.042f, -0.036f, 0.072f);
        const glm::vec3 lElbow = LG + glm::vec3(-0.185f, -0.195f, 0.415f);

        buildLimbBatch(matGloveLeather, WeaponPartRole::LeftHand, [&](u32 bv) {
            // Palm cradling lower-left handguard rail
            appendTaperedLimbVerts(outScene, bv, lWrist, LG + glm::vec3(-0.016f, -0.010f, -0.016f), {0.028f, 0.024f}, {0.027f, 0.021f}, 10);
            // 4 fingers curling cleanly up the right side of the handguard
            for (int f = 0; f < 4; ++f) {
                const f32 dz = -0.036f + static_cast<f32>(f) * 0.017f;
                const glm::vec3 palmBase = LG + glm::vec3(-0.010f, -0.020f, dz);
                const glm::vec3 underRail = LG + glm::vec3(0.020f, -0.014f, dz);
                const glm::vec3 sideTip = LG + glm::vec3(0.024f, 0.012f, dz - 0.004f);
                appendTaperedLimbVerts(outScene, bv, palmBase, underRail, {0.0082f, 0.0078f}, {0.0080f, 0.0075f}, 8);
                appendTaperedLimbVerts(outScene, bv, underRail, sideTip, {0.0078f, 0.0075f}, {0.0068f, 0.0068f}, 8);
            }
            // Tactical thumb along left side of handguard (kept well below optic sightline!)
            appendTaperedLimbVerts(outScene, bv, LG + glm::vec3(-0.028f, -0.008f, 0.020f), LG + glm::vec3(-0.024f, 0.018f, -0.024f), {0.011f, 0.010f}, {0.0085f, 0.0085f}, 8);
        });

        // Carbon knuckle pad + cuff + tactical wristwatch housing on left wrist
        buildLimbBatch(matGloveArmor, WeaponPartRole::LeftHand, [&](u32 bv) {
            appendTaperedLimbVerts(outScene, bv, LG + glm::vec3(-0.024f, -0.022f, -0.034f), LG + glm::vec3(-0.026f, -0.022f, 0.016f), {0.009f, 0.010f}, {0.009f, 0.010f}, 8);
            appendTaperedLimbVerts(outScene, bv, lWrist + glm::vec3(-0.003f, -0.002f, 0.004f), lWrist + glm::vec3(-0.014f, -0.012f, 0.032f), {0.031f, 0.027f}, {0.032f, 0.028f}, 10);
        });
        // Subtle tactical wristwatch bezel & tritium pip on top-outer left wrist
        addViewmodelBox(outScene, lWrist + glm::vec3(-0.012f, 0.021f, 0.024f), {0.013f, 0.005f, 0.013f},
                        matOpticMetal, WeaponPartRole::LeftHand);
        addViewmodelBox(outScene, lWrist + glm::vec3(-0.012f, 0.0265f, 0.024f), {0.003f, 0.001f, 0.003f},
                        matWatchDial, WeaponPartRole::LeftHand);

        // Combat jacket sleeve forearm
        buildLimbBatch(matSleeve, WeaponPartRole::LeftHand, [&](u32 bv) {
            appendTaperedLimbVerts(outScene, bv, lWrist + glm::vec3(-0.012f, -0.010f, 0.026f), lElbow, {0.035f, 0.032f}, {0.047f, 0.044f}, 10);
        });
    }
}

} // namespace g68
