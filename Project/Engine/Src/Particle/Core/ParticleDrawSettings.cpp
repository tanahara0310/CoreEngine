#include "pch.h"
#include "Particle/Core/ParticleDrawSettings.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/JsonManager/JsonManager.h"

#include <algorithm>
#include <array>
#include <string>

namespace CoreEngine
{
    namespace
    {
        /// @brief 連番の絵の進め方の JSON の名前（ParticleFlipbookMode の並び）
        constexpr std::array<const char*, 3> kFlipbookModeKeys = { "lifetime", "fps", "random" };

        ParticleFlipbookMode FlipbookModeFromKey(const std::string& key, ParticleFlipbookMode fallback)
        {
            for (size_t i = 0; i < kFlipbookModeKeys.size(); ++i) {
                if (key == kFlipbookModeKeys[i]) {
                    return static_cast<ParticleFlipbookMode>(i);
                }
            }
            return fallback;
        }

        uint32_t ClampCells(int value)
        {
            return static_cast<uint32_t>(std::clamp(value, 1, static_cast<int>(ParticleDrawSettings::kMaxFlipbookCells)));
        }
    }

    void to_json(nlohmann::json& out, const ParticleDrawSettings& value)
    {
        const ParticleFlipbook& flipbook = value.flipbook;
        out = {
            { "flipbook", {
                { "columns", flipbook.columns },
                { "rows", flipbook.rows },
                { "mode", kFlipbookModeKeys[static_cast<size_t>(flipbook.mode)] },
                { "fps", flipbook.framesPerSecond },
                { "blend", flipbook.blendFrames },
            } },
            { "softness", value.softness },
            { "sort", value.sortByDistance },
            { "stretch", value.velocityStretch },
            { "custom1", value.custom1 },
            { "custom2", value.custom2 },
        };
    }

    void from_json(const nlohmann::json& in, ParticleDrawSettings& value)
    {
        if (!in.is_object()) {
            return;
        }
        if (const auto found = in.find("flipbook"); found != in.end() && found->is_object()) {
            ParticleFlipbook& flipbook = value.flipbook;
            flipbook.columns = ClampCells(JsonManager::SafeGet(*found, "columns", static_cast<int>(flipbook.columns)));
            flipbook.rows = ClampCells(JsonManager::SafeGet(*found, "rows", static_cast<int>(flipbook.rows)));
            flipbook.mode = FlipbookModeFromKey(JsonManager::SafeGet(*found, "mode", std::string()), flipbook.mode);
            flipbook.framesPerSecond = (std::max)(JsonManager::SafeGet(*found, "fps", flipbook.framesPerSecond), 0.0f);
            flipbook.blendFrames = JsonManager::SafeGet(*found, "blend", flipbook.blendFrames);
        }
        value.softness = (std::max)(JsonManager::SafeGet(in, "softness", value.softness), 0.0f);
        value.sortByDistance = JsonManager::SafeGet(in, "sort", value.sortByDistance);
        value.velocityStretch = (std::max)(JsonManager::SafeGet(in, "stretch", value.velocityStretch), 0.0f);
        if (const auto found = in.find("custom1"); found != in.end()) {
            from_json(*found, value.custom1);
        }
        if (const auto found = in.find("custom2"); found != in.end()) {
            from_json(*found, value.custom2);
        }
    }

    ParticleDrawParams ParticleDrawParams::From(const ParticleDrawSettings& settings, bool depthReadable)
    {
        const ParticleFlipbook& flipbook = settings.flipbook;
        ParticleDrawParams params;
        params.flipbookColumns = (std::max)(flipbook.columns, 1u);
        params.flipbookRows = (std::max)(flipbook.rows, 1u);
        params.flipbookMode = static_cast<uint32_t>(flipbook.mode);
        params.flipbookBlend = (flipbook.IsEnabled() && flipbook.blendFrames
            && flipbook.mode != ParticleFlipbookMode::RandomFrame) ? 1u : 0u;
        params.flipbookFramesPerSecond = flipbook.framesPerSecond;
        params.softness = depthReadable ? settings.softness : 0.0f;
        params.time = Time::TimeSinceStartup();
        params.unscaledTime = Time::UnscaledTimeSinceStartup();
        params.deltaTime = Time::DeltaTime();
        return params;
    }
}
