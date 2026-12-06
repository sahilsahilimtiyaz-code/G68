#pragma once

#include "engine/assets/GltfLoader.hpp"

namespace g68 {

class ProceduralArena {
public:
    // Builds default PBR textures + procedural lightmap.
    // Optionally builds the fallback procedural urban block (with ramps, towers, cover, UV1, & collision tris)
    // and/or the fallback 5-part procedural tactical carbine viewmodel.
    static void buildEnvironment(bool buildFallbackMap,
                                 bool buildFallbackWeapon,
                                 LoadedSceneData& outScene,
                                 i32& outLightmapTexIdx);

    // Attaches the tactical EOTech-style holographic red-dot optic (with unlit center reticle aligned to ADS)
    // and sculpted first-person tactical gloved hands & forearms to the active weapon viewmodel.
    static void buildWeaponAttachments(LoadedSceneData& outScene);
};

} // namespace g68
