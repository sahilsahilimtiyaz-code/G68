#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/PlatformServices.hpp"
#include "engine/assets/TextureLoader.hpp"
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace g68 {

struct Vertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec2 uv0;
    glm::vec4 tangent; // xyz = tangent, w = handedness
    glm::vec2 uv1;     // Baked lightmap coordinates
};

struct MaterialDesc {
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    glm::vec3 emissiveFactor{0.0f, 0.0f, 0.0f};
    f32 metallicFactor = 0.0f;
    f32 roughnessFactor = 0.85f;
    f32 emissiveStrength = 1.0f;
    f32 occlusionStrength = 1.0f;
    f32 alphaCutoff = 0.5f;
    i32 albedoTexIndex = -1;
    i32 normalTexIndex = -1;
    i32 mrTexIndex = -1;
    i32 occlusionTexIndex = -1;
    i32 emissiveTexIndex = -1;
    i32 lightmapTexIndex = -1;

    // Procedural micro-surface detail & shader material classification (MaterialUBO.detailParams)
    // 0 = world/default, 1 = gunmetal/anodized, 2 = tactical polymer/grip,
    // 3 = glove/fabric, 4 = unlit holographic reticle, 5 = brass
    u32 surfaceClass = 0;
    f32 detailStrength = 0.0f;
    f32 edgeWear = 0.0f;
    f32 grainScale = 220.0f;
};

struct MeshSubmesh {
    u32 firstIndex = 0;
    u32 indexCount = 0;
    i32 vertexOffset = 0;
    u32 materialIndex = 0;
    AABB localBounds{};
};

enum class WeaponPartRole : u8 {
    Body = 0,
    Magazine = 1,
    Bolt = 2,
    ChargingHandle = 3,
    Trigger = 4,
    IronSights = 5,
    RightHand = 6,
    LeftHand = 7,
};

struct SceneInstance {
    glm::mat4 model{1.0f};
    u32 submeshIndex = 0;
    u32 materialIndex = 0;
    AABB worldBounds{};
    bool castsShadow = true;
    bool useLightmap = false;
    bool isViewmodel = false;
    WeaponPartRole partRole = WeaponPartRole::Body;
};

struct CollisionTriangle {
    glm::vec3 a;
    glm::vec3 b;
    glm::vec3 c;
};

struct LoadedSceneData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    std::vector<ImageData> textures;
    std::vector<MaterialDesc> materials;
    std::vector<MeshSubmesh> submeshes;
    std::vector<SceneInstance> instances;
    std::vector<SceneInstance> viewmodelParts;
    std::vector<CollisionTriangle> collisionTriangles;

    std::string loadedMapName = "PROCEDURAL_URBAN";
    std::string loadedWeaponName = "PROCEDURAL_CARBINE";
    glm::vec3 weaponMuzzleLocalPos{0.0f, 0.012f, -0.45f};
    glm::vec3 weaponEjectionPortLocalPos{0.024f, 0.014f, -0.02f};
    glm::vec3 weaponOpticMountLocalPos{0.0f, 0.044f, -0.02f};
    glm::vec3 weaponRightHandAnchor{0.0f, -0.045f, 0.04f};
    glm::vec3 weaponLeftHandAnchor{0.0f, -0.015f, -0.24f};
    glm::vec3 weaponMagAnchor{0.0f, -0.06f, -0.04f};
    glm::vec3 weaponChargingHandleAnchor{0.0f, 0.040f, 0.10f};
    glm::vec3 weaponAdsPose{0.0f, -0.125f, -0.25f};
    bool hasWeaponOpticMount = false;
    bool hasCustomAdsPose = false;
    u32 shellSubmeshIndex = 0;
    u32 shellMaterialIndex = 0;
    bool hasShellMesh = false;
};

class GltfLoader {
public:
    // Loads a glTF 2.0 / GLB asset from PlatformServices.
    // When asViewmodel == true, instances are appended to outScene.viewmodelParts instead of world instances.
    static bool loadFromAsset(const PlatformServices& platform,
                              const std::string& relativePath,
                              bool astcSupported,
                              bool asViewmodel,
                              i32 defaultLightmapTexIdx,
                              LoadedSceneData& outScene);
};

} // namespace g68
