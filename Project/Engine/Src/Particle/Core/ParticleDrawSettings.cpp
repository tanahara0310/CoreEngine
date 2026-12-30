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

        /// @brief 粒の形の JSON の名前（ParticleRenderMode の並び）
        constexpr std::array<const char*, 2> kRenderModeKeys = { "billboard", "ribbon" };

        /// @brief リボンの UV の JSON の名前（ParticleRibbonUV の並び）
        constexpr std::array<const char*, 2> kRibbonUVKeys = { "stretch", "tile" };

        /// @brief リボンの幅の向きの JSON の名前（ParticleRibbonFacing の並び）
        constexpr std::array<const char*, 2> kRibbonFacingKeys = { "camera", "emitter" };

        /// @brief JSON の名前から並びの番号の値を引く（無ければ fallback）
        template <typename Enum, size_t N>
        Enum EnumFromKey(const std::array<const char*, N>& keys, const std::string& key, Enum fallback)
        {
            for (size_t i = 0; i < keys.size(); ++i) {
                if (key == keys[i]) {
                    return static_cast<Enum>(i);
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
            { "mode", kRenderModeKeys[static_cast<size_t>(value.renderMode)] },
            { "ribbon", {
                { "facing", kRibbonFacingKeys[static_cast<size_t>(value.ribbon.facing)] },
                { "uv", kRibbonUVKeys[static_cast<size_t>(value.ribbon.uv)] },
                { "tileLength", value.ribbon.tileLength },
            } },
            { "flipbook", {
                { "columns", flipbook.columns },
                { "rows", flipbook.rows },
                { "mode", kFlipbookModeKeys[static_cast<size_t>(flipbook.mode)] },
                { "fps", flipbook.framesPerSecond },
                { "blend", flipbook.blendFrames },
            } },
            { "softness", value.softness },
            { "receiveLight", value.receiveLight },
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
        value.renderMode = EnumFromKey(kRenderModeKeys, JsonManager::SafeGet(in, "mode", std::string()), value.renderMode);
        if (const auto found = in.find("ribbon"); found != in.end() && found->is_object()) {
            value.ribbon.facing = EnumFromKey(
                kRibbonFacingKeys, JsonManager::SafeGet(*found, "facing", std::string()), value.ribbon.facing);
            value.ribbon.uv = EnumFromKey(kRibbonUVKeys, JsonManager::SafeGet(*found, "uv", std::string()), value.ribbon.uv);
            value.ribbon.tileLength = (std::max)(JsonManager::SafeGet(*found, "tileLength", value.ribbon.tileLength), 0.01f);
        }
        if (const auto found = in.find("flipbook"); found != in.end() && found->is_object()) {
            ParticleFlipbook& flipbook = value.flipbook;
            flipbook.columns = ClampCells(JsonManager::SafeGet(*found, "columns", static_cast<int>(flipbook.columns)));
            flipbook.rows = ClampCells(JsonManager::SafeGet(*found, "rows", static_cast<int>(flipbook.rows)));
            flipbook.mode = EnumFromKey(kFlipbookModeKeys, JsonManager::SafeGet(*found, "mode", std::string()), flipbook.mode);
            flipbook.framesPerSecond = (std::max)(JsonManager::SafeGet(*found, "fps", flipbook.framesPerSecond), 0.0f);
            flipbook.blendFrames = JsonManager::SafeGet(*found, "blend", flipbook.blendFrames);
        }
        value.softness = (std::max)(JsonManager::SafeGet(in, "softness", value.softness), 0.0f);
        value.receiveLight = JsonManager::SafeGet(in, "receiveLight", value.receiveLight);
        value.sortByDistance = JsonManager::SafeGet(in, "sort", value.sortByDistance);
        value.velocityStretch = (std::max)(JsonManager::SafeGet(in, "stretch", value.velocityStretch), 0.0f);
        if (const auto found = in.find("custom1"); found != in.end()) {
            from_json(*found, value.custom1);
        }
        if (const auto found = in.find("custom2"); found != in.end()) {
            from_json(*found, value.custom2);
        }
    }

    ParticleDrawParams ParticleDrawParams::From(
        const ParticleDrawSettings& settings, bool depthReadable, bool lightReadable, bool ribbon)
    {
        const ParticleFlipbook flipbook = ribbon ? ParticleFlipbook{} : settings.flipbook;
        ParticleDrawParams params;
        params.ribbon = ribbon ? 1u : 0u;
        params.flipbookColumns = (std::max)(flipbook.columns, 1u);
        params.flipbookRows = (std::max)(flipbook.rows, 1u);
        params.flipbookMode = static_cast<uint32_t>(flipbook.mode);
        params.flipbookBlend = (flipbook.IsEnabled() && flipbook.blendFrames
            && flipbook.mode != ParticleFlipbookMode::RandomFrame) ? 1u : 0u;
        params.flipbookFramesPerSecond = flipbook.framesPerSecond;
        params.softness = depthReadable ? settings.softness : 0.0f;
        params.receiveLight = (settings.receiveLight && lightReadable) ? 1u : 0u;
        params.time = Time::TimeSinceStartup();
        params.unscaledTime = Time::UnscaledTimeSinceStartup();
        params.deltaTime = Time::DeltaTime();
        return params;
    }
}
