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
};

} // namespace g68
