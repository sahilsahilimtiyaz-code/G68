#pragma once

#include "engine/core/Types.hpp"

namespace g68 {

enum class QualityTier : u32 {
    Ultra_Flagship_120FPS = 0,
    Balanced_60FPS = 1,
    Low_Mobile_60FPS = 2,
};

struct GraphicsQualityProfile {
    QualityTier tier = QualityTier::Ultra_Flagship_120FPS;
    const char* name = "Ultra_Flagship_120FPS";
    f32 resolutionScale = 1.0f;     // 1.00, 0.85, 0.70
    u32 shadowMapResolution = 2048; // 2048, 1024, 512
    f32 maxAnisotropy = 8.0f;       // 8.0, 4.0, 1.0
    u32 targetFrameRate = 120;      // 120, 60, 60

    static constexpr GraphicsQualityProfile fromTier(QualityTier t) noexcept {
        switch (t) {
            case QualityTier::Ultra_Flagship_120FPS:
                return {t, "Ultra_Flagship_120FPS", 1.0f, 2048, 8.0f, 120};
            case QualityTier::Balanced_60FPS:
                return {t, "Balanced_60FPS", 0.85f, 1024, 4.0f, 60};
            case QualityTier::Low_Mobile_60FPS:
            default:
                return {QualityTier::Low_Mobile_60FPS, "Low_Mobile_60FPS", 0.70f, 512, 1.0f, 60};
        }
    }

    static constexpr QualityTier nextTier(QualityTier t) noexcept {
        return static_cast<QualityTier>((static_cast<u32>(t) + 1u) % 3u);
    }
};

} // namespace g68
