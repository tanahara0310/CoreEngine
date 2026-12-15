#include "pch.h"
#include "ParticlePresetManager.h"
#include "IParticleSystem.h"
#include "Modules/MainModule.h"
#include "Modules/EmissionModule.h"
#include "Modules/ShapeModule.h"
#include "Modules/VelocityModule.h"
#include "Modules/ColorModule.h"
#include "Modules/ForceModule.h"
#include "Modules/SizeModule.h"
#include "Modules/RotationModule.h"
#include "Modules/NoiseModule.h"
#include "Modules/CollisionModule.h"
#include "Utility/JsonManager/JsonFields.h"
#include "Utility/Logger/Logger.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

#ifdef CORE_EDITOR
#include "Editor/ImGui/ImguiManager.h"
#endif

// Windows.hのマクロ干渉を回避
#ifdef CreateDirectory
#undef CreateDirectory
#endif

namespace CoreEngine
{
namespace
{
    /// @brief 書き出すプリセットの版（放出位置は持たない）
    constexpr const char* kPresetVersion = "2.4";

    /// @brief モジュール 1 つの設定と有効を、プリセットの key の欄へ書く
    /// @param fields 設定の項目の並び（JsonFields の形）
    template <class TModule, class Fields>
    void SaveModule(json& presetData, const char* key, const TModule& module, Fields&& fields)
    {
        json moduleJson;
        JsonFields::WriteFields(moduleJson, module.GetData(), fields);
        moduleJson["enabled"] = module.IsEnabled();
        presetData[key] = moduleJson;
    }

    /// @brief プリセットの key の欄から、モジュール 1 つの設定と有効を読む（欄が無ければ何もしない）
    /// @param defaultEnabled 欄に有効が無いときの有効
    /// @param fields 設定の項目の並び（既定の値の設定へ欄の値を読む）
    template <class TModule, class Fields>
    void LoadModule(const json& presetData, const char* key, TModule& module, bool defaultEnabled, Fields&& fields)
    {
        if (!presetData.contains(key)) {
            return;
        }
        const json& moduleJson = presetData[key];
        typename TModule::Data data;
        JsonFields::ReadFields(moduleJson, data, fields);
        module.SetData(data);
        module.SetEnabled(JsonManager::SafeGet(moduleJson, "enabled", defaultEnabled));
    }

    /// @brief MainModule の設定の項目（シミュレーション空間は欄が無ければローカル）
    constexpr auto kMainFields = [](auto& data, auto&& field) {
        field("duration", data.duration);
        field("looping", data.looping);
        field("playOnAwake", data.playOnAwake);
        field("maxParticles", data.maxParticles);
        field("simulationSpace", data.simulationSpace, JsonFields::IfMissing(MainModule::SimulationSpace::Local));
        field("startLifetime", data.startLifetime);
        field("startSpeed", data.startSpeed);
        field("startSize", data.startSize);
        field("startSize3D", data.startSize3D);
        field("startSizeY", data.startSizeY);
        field("startSizeZ", data.startSizeZ);
        field("startRotation", data.startRotation);
        field("startRotationRandomness", data.startRotationRandomness);
        field("startColor", data.startColor);
        field("startColorRandomness", data.startColorRandomness);
        field("gravityModifier", data.gravityModifier);
    };

    /// @brief EmissionModule の設定の項目（バーストの並びは WriteBursts・ReadBursts）
    constexpr auto kEmissionFields = [](auto& data, auto&& field) {
        field("rateOverTime", data.rateOverTime);
    };

    /// @brief バーストの並びを放出の欄へ書く
    void WriteBursts(json& presetData, const EmissionModule& emission)
    {
        json bursts = json::array();
        for (const ParticleBurst& burst : emission.GetData().bursts) {
            bursts.push_back({
                { "time", burst.time },
                { "count", burst.count },
                { "cycles", burst.cycles },
                { "interval", burst.interval },
            });
        }
        presetData["emission"]["bursts"] = std::move(bursts);
    }

    /// @brief 放出の欄からバーストの並びを読む（並びが無ければ版 2.2 までの 1 つのバーストとして読む）
    void ReadBursts(const json& presetData, EmissionModule& emission)
    {
        if (!presetData.contains("emission")) {
            return;
        }
        const json& emissionJson = presetData["emission"];
        std::vector<ParticleBurst> bursts;
        if (const auto it = emissionJson.find("bursts"); it != emissionJson.end() && it->is_array()) {
            for (const json& item : *it) {
                ParticleBurst burst;
                burst.time = JsonManager::SafeGet(item, "time", burst.time);
                burst.count = JsonManager::SafeGet(item, "count", burst.count);
                burst.cycles = (std::max)(JsonManager::SafeGet(item, "cycles", burst.cycles), 1u);
                burst.interval = JsonManager::SafeGet(item, "interval", burst.interval);
                bursts.push_back(burst);
            }
        } else if (const uint32_t count = JsonManager::SafeGet(emissionJson, "burstCount", 0u); count > 0) {
            ParticleBurst burst;
            burst.time = JsonManager::SafeGet(emissionJson, "burstTime", 0.0f);
            burst.count = count;
            burst.cycles = 1;
            bursts.push_back(burst);
        }
        emission.GetData().bursts = std::move(bursts);
    }

    /// @brief ShapeModule の設定の項目
    constexpr auto kShapeFields = [](auto& data, auto&& field) {
        field("shapeType", data.shapeType);
        field("scale", data.scale);
        field("radius", data.radius);
        field("innerRadius", data.innerRadius);
        field("height", data.height);
        field("angle", data.angle);
        field("randomPositionRange", data.randomPositionRange);
        field("emitFromSurface", data.emitFromSurface);
        field("emissionDirection", data.emissionDirection);
        field("circlePlane", data.circlePlane);
    };

    /// @brief VelocityModule の設定の項目
    constexpr auto kVelocityFields = [](auto& data, auto&& field) {
        field("startSpeed", data.startSpeed);
        field("randomSpeedRange", data.randomSpeedRange);
        field("useRandomDirection", data.useRandomDirection);
        field("spreadAngle", data.spreadAngle);
        field("speedOverLifetime", data.speedOverLifetime);
        field("orbital", data.orbital);
        field("orbitalOffset", data.orbitalOffset);
        field("radial", data.radial);
    };

    /// @brief ColorModule の設定の項目
    constexpr auto kColorFields = [](auto& data, auto&& field) {
        field("color", data.color);
    };

    /// @brief ForceModule の設定の項目
    constexpr auto kForceFields = [](auto& data, auto&& field) {
        field("gravity", data.gravity);
        field("wind", data.wind);
        field("drag", data.drag);
        field("acceleration", data.acceleration);
        field("areaMin", data.area.min);
        field("areaMax", data.area.max);
        field("useAccelerationField", data.useAccelerationField);
    };

    /// @brief SizeModule の設定の項目
    constexpr auto kSizeFields = [](auto& data, auto&& field) {
        field("size", data.size);
    };

    /// @brief RotationModule の設定の項目
    constexpr auto kRotationFields = [](auto& data, auto&& field) {
        field("rotationSpeed", data.rotationSpeed);
        field("rotationSpeedRandomness", data.rotationSpeedRandomness);
        field("use2DRotation", data.use2DRotation);
        field("rotation2DSpeed", data.rotation2DSpeed);
        field("rotation2DSpeedRandomness", data.rotation2DSpeedRandomness);
        field("rotationDirection", data.rotationDirection);
        field("speedOverLifetime", data.speedOverLifetime);
        field("limitRotationRange", data.limitRotationRange);
        field("minRotation", data.minRotation);
        field("maxRotation", data.maxRotation);
        field("alignToVelocity", data.alignToVelocity);
        field("velocityAlignmentStrength", data.velocityAlignmentStrength);
    };

    /// @brief NoiseModule の設定の項目
    constexpr auto kNoiseFields = [](auto& data, auto&& field) {
        field("strength", data.strength);
        field("frequency", data.frequency);
        field("scrollSpeed", data.scrollSpeed);
        field("damping", data.damping);
        field("positionAmount", data.positionAmount);
    };

    /// @brief CollisionModule の設定の項目
    constexpr auto kCollisionFields = [](auto& data, auto&& field) {
        field("planeHeight", data.planeHeight);
        field("contactOffset", data.contactOffset);
        field("bounce", data.bounce);
        field("friction", data.friction);
        field("restSpeed", data.restSpeed);
        field("roll", data.roll);
        field("rollRadius", data.rollRadius);
        field("useParticleScale", data.useParticleScale);
        field("killOnHit", data.killOnHit);
    };

    /// @brief 割合のばらつき（基の値 ± 基の値 × 割合）を 2 つの値の間にする
    ParticleValue FromRandomness(float base, float randomness)
    {
        if (randomness <= 0.0f) {
            return ParticleValue::MakeConstant(base);
        }
        return ParticleValue::MakeBetween((std::max)(base - base * randomness, 0.0f), base + base * randomness);
    }

    /// @brief 大きさの 5 つの式（0 から 1 へ変わる形）を曲線の点にする
    std::vector<Vector2> LegacySizeShape(int curve)
    {
        if (curve == 0) {
            return { { 0.0f, 0.0f }, { 1.0f, 1.0f } };
        }
        std::vector<Vector2> keys;
        constexpr int kSteps = 8;
        for (int i = 0; i <= kSteps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSteps);
            float f = t;
            switch (curve) {
            case 1:
                f = t * t;
                break;
            case 2:
                f = 1.0f - (1.0f - t) * (1.0f - t);
                break;
            case 3:
                f = (t < 0.5f) ? (2.0f * t * t) : (1.0f - 2.0f * (1.0f - t) * (1.0f - t));
                break;
            default:
                break;
            }
            keys.push_back({ t, f });
        }
        return keys;
    }

    /// @brief 点の高さを -1〜1 に収めた曲線にする（はみ出す分は倍率へ回す）
    ParticleValue CurveWithinUnit(std::vector<Vector2> keys)
    {
        float scale = 0.0f;
        for (const Vector2& key : keys) {
            scale = (std::max)(scale, std::fabs(key.y));
        }
        if (scale <= 1.0f) {
            return ParticleValue::MakeCurve(std::move(keys));
        }
        for (Vector2& key : keys) {
            key.y /= scale;
        }
        return ParticleValue::MakeCurve(std::move(keys), scale);
    }

    /// @brief 版 2.4 より前の形式（数と割合のばらつき・2 色の変化・大きさの 5 つの式・回転の 2 つの倍率）を読み替える
    /// @details 新しい形式の欄があればそちらを使う。古い形式と同じ見た目になる値にする
    void ConvertLegacyValues(const json& preset, IParticleSystem& system)
    {
        const json empty = json::object();
        const json& main = preset.contains("main") && preset["main"].is_object() ? preset["main"] : empty;
        const json& size = preset.contains("size") && preset["size"].is_object() ? preset["size"] : empty;
        const json& color = preset.contains("color") && preset["color"].is_object() ? preset["color"] : empty;
        const json& rotation = preset.contains("rotation") && preset["rotation"].is_object() ? preset["rotation"] : empty;

        MainModule::MainData& mainData = system.GetMainModule().GetData();

        // 寿命と速さ
        if (main.contains("startLifetime") && main["startLifetime"].is_number()) {
            mainData.startLifetime = FromRandomness(main["startLifetime"].get<float>(),
                JsonManager::SafeGet(main, "startLifetimeRandomness", 0.0f));
        }
        if (main.contains("startSpeed") && main["startSpeed"].is_number()) {
            mainData.startSpeed = FromRandomness(main["startSpeed"].get<float>(),
                JsonManager::SafeGet(main, "startSpeedRandomness", 0.0f));
        }

        // 大きさの変化（始めの大きさに掛ける倍率の曲線にする）
        const bool legacySize = !size.contains("size") && size.contains("sizeCurve");
        const bool sizeActive = legacySize && system.GetSizeModule().IsEnabled()
            && JsonManager::SafeGet(size, "sizeOverLifetime", true);
        const bool size3D = JsonManager::SafeGet(size, "use3DSize", false);
        if (main.contains("startSize") && main["startSize"].is_array()) {
            const Vector3 base = JsonManager::JsonToVector3(main["startSize"]);
            const float randomness = JsonManager::SafeGet(main, "startSizeRandomness", 0.0f);
            if (sizeActive && !size3D) {
                // 古い形式は大きさを変えるとき X の値だけで縦横をそろえる
                mainData.startSize = FromRandomness(base.x, randomness);
                mainData.startSize3D = false;
            } else if (randomness <= 0.0f && base.x == base.y && base.x == base.z) {
                mainData.startSize = ParticleValue::MakeConstant(base.x);
                mainData.startSize3D = false;
            } else {
                // 古い形式は軸ごとに別の乱数を使う
                mainData.startSize = FromRandomness(base.x, randomness);
                mainData.startSizeY = FromRandomness(base.y, randomness);
                mainData.startSizeZ = FromRandomness(base.z, randomness);
                mainData.startSize3D = true;
            }
        }
        if (legacySize) {
            SizeModule::SizeData& sizeData = system.GetSizeModule().GetData();
            const int curve = JsonManager::SafeGet(size, "sizeCurve", 0);
            if (!JsonManager::SafeGet(size, "sizeOverLifetime", true) || curve == 4) {
                sizeData.size = ParticleValue::MakeConstant(1.0f);
            } else {
                const Vector3 base = main.contains("startSize") && main["startSize"].is_array()
                    ? JsonManager::JsonToVector3(main["startSize"]) : Vector3{ 1.0f, 1.0f, 1.0f };
                const float end = size3D ? JsonManager::SafeGetVector3(size, "endSize3D", { 0.0f, 0.0f, 0.0f }).x
                                         : JsonManager::SafeGet(size, "endSize", 0.0f);
                const float ratio = base.x > 0.0f ? end / base.x : 1.0f;
                std::vector<Vector2> keys = LegacySizeShape(curve);
                for (Vector2& key : keys) {
                    key.y = 1.0f + (ratio - 1.0f) * key.y;
                }
                sizeData.size = CurveWithinUnit(std::move(keys));
            }
        }

        // 色の変化（始めの色を白にして、始めの色から終わりの色へのグラデーションを掛ける）
        if (!color.contains("color") && (color.contains("endColor") || color.contains("useGradient"))) {
            ColorModule::ColorOverLifetime& colorData = system.GetColorModule().GetData();
            const bool colorActive = system.GetColorModule().IsEnabled() && JsonManager::SafeGet(color, "useGradient", true);
            if (colorActive) {
                const Vector4 from = mainData.startColor.color;
                const Vector4 to = JsonManager::SafeGetVector4(color, "endColor", { 1.0f, 1.0f, 1.0f, 0.0f });
                const float start = std::clamp(JsonManager::SafeGet(color, "startRatio", 0.0f), 0.0f, 0.999f);
                ParticleGradient gradient = ParticleGradient::MakeTwoColors(from, to);
                if (start > 0.0f) {
                    gradient.colorKeys.insert(gradient.colorKeys.begin() + 1, { start, { from.x, from.y, from.z } });
                    gradient.alphaKeys.insert(gradient.alphaKeys.begin() + 1, { start, from.w });
                }
                colorData.color = ParticleColorValue::MakeGradient(std::move(gradient));
                mainData.startColor = ParticleColorValue::MakeColor({ 1.0f, 1.0f, 1.0f, 1.0f });
            } else {
                colorData.color = ParticleColorValue::MakeColor({ 1.0f, 1.0f, 1.0f, 1.0f });
            }
        }

        // 回転の速さの 2 つの倍率（始めから終わりへ直線で変わる）
        if (!rotation.contains("speedOverLifetime") && rotation.contains("rotationOverLifetime")) {
            RotationModule::RotationData& rotationData = system.GetRotationModule().GetData();
            if (JsonManager::SafeGet(rotation, "rotationOverLifetime", false)) {
                rotationData.speedOverLifetime = CurveWithinUnit({
                    { 0.0f, JsonManager::SafeGet(rotation, "startRotationSpeedMultiplier", 1.0f) },
                    { 1.0f, JsonManager::SafeGet(rotation, "endRotationSpeedMultiplier", 1.0f) } });
            } else {
                rotationData.speedOverLifetime = ParticleValue::MakeConstant(1.0f);
            }
        }
    }
}

json ParticlePresetManager::ToJson(IParticleSystem& particleSystem)
{
    json presetData;

    // ビルボードタイプとブレンドモードの保存
    presetData["billboardType"] = static_cast<int>(particleSystem.GetBillboardType());
    presetData["blendMode"] = static_cast<int>(particleSystem.GetBlendMode());

    // 各モジュールの保存
    SaveModule(presetData, "main", particleSystem.GetMainModule(), kMainFields);
    SaveModule(presetData, "emission", particleSystem.GetEmissionModule(), kEmissionFields);
    WriteBursts(presetData, particleSystem.GetEmissionModule());
    SaveModule(presetData, "shape", particleSystem.GetShapeModule(), kShapeFields);
    SaveModule(presetData, "velocity", particleSystem.GetVelocityModule(), kVelocityFields);
    SaveModule(presetData, "color", particleSystem.GetColorModule(), kColorFields);
    SaveModule(presetData, "force", particleSystem.GetForceModule(), kForceFields);
    SaveModule(presetData, "size", particleSystem.GetSizeModule(), kSizeFields);
    SaveModule(presetData, "rotation", particleSystem.GetRotationModule(), kRotationFields);
    SaveModule(presetData, "noise", particleSystem.GetNoiseModule(), kNoiseFields);

    // CollisionModuleの保存（床との当たり判定。CPU版だけが持つ）
    if (CollisionModule* const collision = particleSystem.GetCollisionModule()) {
        SaveModule(presetData, "collision", *collision, kCollisionFields);
    }

    // メタデータ
    presetData["version"] = kPresetVersion;
    return presetData;
}

bool ParticlePresetManager::SavePreset(IParticleSystem* particleSystem, const std::string& filePath)
{
    const bool success = particleSystem && JsonManager::GetInstance().SaveJson(filePath, ToJson(*particleSystem));
    if (success) {
        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Resource,
            "ParticlePresetManager: プリセットを保存しました: {}", filePath);
        needUpdateFileList_ = true;

        // 保存したファイルを現在のプリセットとして設定
        currentPresetPath_ = filePath;
        currentPresetName_ = GetFileNameWithoutExtension(std::filesystem::path(filePath).filename().string());
    } else {
        Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Resource,
            "ParticlePresetManager: プリセットを保存できませんでした: {}", filePath);
    }

    return success;
}

void ParticlePresetManager::FromJson(IParticleSystem& particleSystem, const json& presetData)
{
    if (!presetData.is_object()) {
        return;
    }

    // ビルボードタイプとブレンドモードの読み込み（範囲外の値は無視する）
    if (const int billboard = JsonManager::SafeGet(presetData, "billboardType", -1);
        billboard >= 0 && billboard <= static_cast<int>(BillboardType::VelocityAligned)) {
        particleSystem.SetBillboardType(static_cast<BillboardType>(billboard));
    }
    if (const int blend = JsonManager::SafeGet(presetData, "blendMode", -1);
        blend >= 0 && blend < static_cast<int>(kBlendModeCount)) {
        particleSystem.SetBlendMode(static_cast<BlendMode>(blend));
    }

    // 各モジュールの読み込み
    LoadModule(presetData, "main", particleSystem.GetMainModule(), true, kMainFields);
    LoadModule(presetData, "emission", particleSystem.GetEmissionModule(), true, kEmissionFields);
    ReadBursts(presetData, particleSystem.GetEmissionModule());
    LoadModule(presetData, "shape", particleSystem.GetShapeModule(), true, kShapeFields);
    LoadModule(presetData, "velocity", particleSystem.GetVelocityModule(), true, kVelocityFields);
    LoadModule(presetData, "color", particleSystem.GetColorModule(), true, kColorFields);
    LoadModule(presetData, "force", particleSystem.GetForceModule(), true, kForceFields);
    LoadModule(presetData, "size", particleSystem.GetSizeModule(), true, kSizeFields);
    LoadModule(presetData, "rotation", particleSystem.GetRotationModule(), true, kRotationFields);
    LoadModule(presetData, "noise", particleSystem.GetNoiseModule(), true, kNoiseFields);

    // CollisionModuleの読み込み（床との当たり判定。CPU版だけが持つ）
    // 既定は無効なので、collision セクションが無いプリセットは触らない
    if (CollisionModule* const collision = particleSystem.GetCollisionModule()) {
        LoadModule(presetData, "collision", *collision, false, kCollisionFields);
    }

    ConvertLegacyValues(presetData, particleSystem);
}

bool ParticlePresetManager::LoadPreset(IParticleSystem* particleSystem, const std::string& filePath)
{
    auto& jsonManager = JsonManager::GetInstance();
    if (!particleSystem || !jsonManager.FileExists(filePath)) {
        Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Resource,
            "ParticlePresetManager: プリセットが見つかりません: {}", filePath);
        return false;
    }

    const json presetData = jsonManager.LoadJson(filePath);
    if (presetData.empty()) {
        Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Resource,
            "ParticlePresetManager: プリセットを読めませんでした: {}", filePath);
        return false;
    }
    FromJson(*particleSystem, presetData);

    // 現在のプリセット情報を保存
    currentPresetPath_ = filePath;
    currentPresetName_ = GetFileNameWithoutExtension(std::filesystem::path(filePath).filename().string());

    Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Resource,
        "ParticlePresetManager: プリセット（版 {}）を読み込みました: {}",
        JsonManager::SafeGet<std::string>(presetData, "version", "1.0"), filePath);
    return true;
}

std::vector<std::string> ParticlePresetManager::GetPresetList(const std::string& directory)
{
    std::vector<std::string> fileList;

    try {
        if (!std::filesystem::exists(directory)) {
            return fileList;
        }

        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                fileList.push_back(entry.path().filename().string());
            }
        }
    }
    catch (const std::exception& e) {
        Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Resource,
            "ParticlePresetManager: プリセットの一覧を作れませんでした: {}", e.what());
    }

    return fileList;
}

void ParticlePresetManager::ShowImGui(IParticleSystem* particleSystem)
{
#ifdef CORE_EDITOR
    ImGui::PushID(this);

    // ── ツールバー行: プリセット名 + 保存/読み込みボタン ──
    if (currentPresetPath_.empty()) {
        ImGui::TextDisabled("プリセット: なし");
    } else {
        ImGui::Text("プリセット:");
        UI::SameLine();
        ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.4f, 1.0f), "%s", currentPresetName_.c_str());
        UI::Tooltip(currentPresetPath_.c_str());
    }

    // 上書き保存（プリセット未読み込み時は無効）
    {
        UI::Scope::DisabledScope ds(currentPresetPath_.empty());
        if (ImGui::Button("上書き保存")) {
            const bool ok = SaveCurrentPreset(particleSystem);
            SetStatus(ok ? "上書き保存しました: " + currentPresetName_
                         : "上書き保存に失敗しました", !ok);
        }
        UI::Tooltip("現在のプリセットファイルに保存します");
    }

    UI::SameLine();
    if (ImGui::Button("別名で保存...")) {
        ImGui::OpenPopup("PresetSaveAsPopup");
    }

    UI::SameLine();
    if (ImGui::Button("読み込む...")) {
        UpdatePresetFileList();
        needUpdateFileList_ = false;
        ImGui::OpenPopup("PresetLoadPopup");
    }

    // ── 別名保存ポップアップ ──
    if (auto popup = UI::Scope::PopupScope("PresetSaveAsPopup")) {
        ImGui::Text("プリセットを保存");
        UI::Separator();

        UI::InputTextWithHint("ファイル名", "例: Fire01", saveFileNameBuffer_, sizeof(saveFileNameBuffer_));
        if (UI::InputText("保存先", directoryPathBuffer_, sizeof(directoryPathBuffer_))) {
            needUpdateFileList_ = true;
        }

        const bool nameEmpty = (saveFileNameBuffer_[0] == '\0');
        {
            UI::Scope::DisabledScope ds(nameEmpty);
            if (ImGui::Button("保存", ImVec2(120, 0))) {
                std::string fileName = saveFileNameBuffer_;
                if (fileName.find(".json") == std::string::npos) {
                    fileName += ".json";
                }

                // ディレクトリが存在しない場合は作成
                JsonManager::GetInstance().CreateJsonDirectory(directoryPathBuffer_);

                const std::string fullPath = BuildPresetPath(fileName);
                const bool ok = SavePreset(particleSystem, fullPath);
                SetStatus(ok ? "保存しました: " + fileName
                             : "保存に失敗しました: " + fileName, !ok);
                ImGui::CloseCurrentPopup();
            }
        }
        UI::SameLine();
        if (ImGui::Button("キャンセル", ImVec2(120, 0))) {
            ImGui::CloseCurrentPopup();
        }
    }

    // ── 読み込みポップアップ ──
    if (auto popup = UI::Scope::PopupScope("PresetLoadPopup")) {
        ImGui::Text("プリセットを読み込み");
        UI::Separator();

        if (UI::InputText("フォルダ", directoryPathBuffer_, sizeof(directoryPathBuffer_))) {
            needUpdateFileList_ = true;
        }
        UI::SameLine();
        if (ImGui::Button("更新") || needUpdateFileList_) {
            UpdatePresetFileList();
            needUpdateFileList_ = false;
        }

        if (presetFileList_.empty()) {
            UI::Hint("プリセットファイルが見つかりません");
        } else {
            if (auto child = UI::Scope::ChildScope("PresetList", ImVec2(320, 180), ImGuiChildFlags_Border)) {
                for (size_t i = 0; i < presetFileList_.size(); ++i) {
                    const bool isSelected = (selectedPresetIndex_ == static_cast<int>(i));
                    if (ImGui::Selectable(GetFileNameWithoutExtension(presetFileList_[i]).c_str(), isSelected,
                        ImGuiSelectableFlags_AllowDoubleClick)) {
                        selectedPresetIndex_ = static_cast<int>(i);

                        // ダブルクリックで即読み込み
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            const std::string fullPath = BuildPresetPath(presetFileList_[i]);
                            const bool ok = LoadPreset(particleSystem, fullPath);
                            SetStatus(ok ? "読み込みました: " + presetFileList_[i]
                                         : "読み込みに失敗しました: " + presetFileList_[i], !ok);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                }
            }
            UI::Hint("ダブルクリックで読み込み");

            const bool hasSelection =
                (selectedPresetIndex_ >= 0 && selectedPresetIndex_ < static_cast<int>(presetFileList_.size()));
            {
                UI::Scope::DisabledScope ds(!hasSelection);
                if (ImGui::Button("読み込む", ImVec2(120, 0)) && hasSelection) {
                    const std::string& fileName = presetFileList_[selectedPresetIndex_];
                    const std::string fullPath = BuildPresetPath(fileName);
                    const bool ok = LoadPreset(particleSystem, fullPath);
                    SetStatus(ok ? "読み込みました: " + fileName
                                 : "読み込みに失敗しました: " + fileName, !ok);
                    ImGui::CloseCurrentPopup();
                }
            }
            UI::SameLine();
            if (ImGui::Button("キャンセル", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
            }
        }
    }

    // ── 操作結果の一時表示 ──
    if (!statusMessage_.empty() && ImGui::GetTime() < statusExpireTime_) {
        const ImVec4 color = statusIsError_
            ? ImVec4(0.95f, 0.4f, 0.35f, 1.0f)
            : ImVec4(0.3f, 0.9f, 0.4f, 1.0f);
        ImGui::TextColored(color, "%s", statusMessage_.c_str());
    }

    ImGui::PopID();
#else
    (void)particleSystem; // 未使用警告を抑制
#endif // CORE_EDITOR
}

void ParticlePresetManager::SetStatus(const std::string& message, bool isError)
{
#ifdef CORE_EDITOR
    statusMessage_ = message;
    statusIsError_ = isError;
    statusExpireTime_ = ImGui::GetTime() + 4.0; // 4秒間表示
#else
    (void)message; (void)isError;
#endif
}

std::string ParticlePresetManager::BuildPresetPath(const std::string& fileName) const
{
    std::string dir = directoryPathBuffer_;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') {
        dir += '/';
    }
    return dir + fileName;
}

void ParticlePresetManager::UpdatePresetFileList()
{
    presetFileList_ = GetPresetList(directoryPathBuffer_);
    selectedPresetIndex_ = -1;
}

std::string ParticlePresetManager::GetFileNameWithoutExtension(const std::string& filename)
{
    size_t lastDot = filename.find_last_of('.');
    if (lastDot != std::string::npos) {
        return filename.substr(0, lastDot);
    }
    return filename;
}

bool ParticlePresetManager::SaveCurrentPreset(IParticleSystem* particleSystem)
{
    if (currentPresetPath_.empty()) {
        return false;
    }

    // 現在読み込まれているプリセットファイルに上書き保存
    return SavePreset(particleSystem, currentPresetPath_);
}
}
