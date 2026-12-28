#include "pch.h"
#include "MaterialInstance.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Utility/JsonManager/JsonManager.h"

namespace CoreEngine
{
    using namespace CoreEngine::MathCore;

    void MaterialInstance::Initialize(GraphicsCore& graphics)
    {
        InitializeBuffer(graphics.GetConstantBufferPool());

        // PBR デフォルト値: 白・ライティング有効・非金属・中程度の粗さ
        // ファクターはテクスチャと乗算されるため、テクスチャ有りマテリアルでは
        // ModelLoader が読み込んだアセット側ファクターで上書きされる。
        materialData_.color = { 1.0f, 1.0f, 1.0f, 1.0f };
        materialData_.uvTransform = Matrix::Identity();
        materialData_.metallic = 0.0f;
        materialData_.roughness = 0.5f;
        materialData_.occlusionStrength = 1.0f;
        materialData_.useNormalMap = 0;
        materialData_.emissiveFactor = { 0.0f, 0.0f, 0.0f };
        materialData_.enableLighting = 1;
        materialData_.enableDithering = 1;
        materialData_.ditheringScale = 1.0f;
        materialData_.alphaCutoff = 0.5f;
        // 頂点アニメーションは既定で動かさない（植物・魚のモデルでマテリアルから選ぶ）
        materialData_.vertexAnimation = static_cast<int32_t>(VertexAnimationType::None);
        materialData_.vertexAnimStrength = 1.0f;
        materialData_.vertexAnimSpeed = 1.0f;
        materialData_.translucency = 0.0f;
        materialData_.surfaceFlags = 0;
        Upload();
    }

    nlohmann::json MaterialInstance::ToJson() const
    {
        nlohmann::json m;
        m["color"] = JsonManager::Vector4ToJson(GetColor());
        m["lighting"] = IsLightingEnabled();
        m["metallic"] = GetMetallic();
        m["roughness"] = GetRoughness();
        m["occlusionStrength"] = GetOcclusionStrength();
        m["emissive"] = JsonManager::Vector3ToJson(GetEmissiveFactor());
        m["normalMap"] = IsNormalMapEnabled();
        m["dithering"] = IsDitheringEnabled();
        m["ditheringScale"] = GetDitheringScale();
        m["alphaCutoff"] = GetAlphaCutoff();
        m["vertexAnimation"] = static_cast<int>(GetVertexAnimation());
        m["vertexAnimStrength"] = GetVertexAnimStrength();
        m["vertexAnimSpeed"] = GetVertexAnimSpeed();
        m["translucency"] = GetTranslucency();
        m["rayReflection"] = IsRayReflectionEnabled();
        // 片面の材質には書かない
        if (IsTwoSided()) {
            m["twoSided"] = true;
        }
        // デカールを受ける材質には書かない
        if (!ReceivesDecals()) {
            m["receivesDecals"] = false;
        }
        // 雨に濡れる材質には書かない
        if (!ReceivesRain()) {
            m["receivesRain"] = false;
        }
        return m;
    }

    void MaterialInstance::FromJson(const nlohmann::json& m)
    {
        if (m.contains("color")) {
            SetColor(JsonManager::JsonToVector4(m["color"]));
        }
        SetLightingEnabled(JsonManager::SafeGet<bool>(m, "lighting", IsLightingEnabled()));
        SetMetallic(JsonManager::SafeGet<float>(m, "metallic", GetMetallic()));
        SetRoughness(JsonManager::SafeGet<float>(m, "roughness", GetRoughness()));

        // 旧フォーマットの "ao"（定数AO）は occlusionStrength として読み替える
        SetOcclusionStrength(JsonManager::SafeGet<float>(m, "occlusionStrength",
            JsonManager::SafeGet<float>(m, "ao", GetOcclusionStrength())));

        if (m.contains("emissive")) {
            SetEmissiveFactor(JsonManager::JsonToVector3(m["emissive"]));
        }
        SetNormalMapEnabled(JsonManager::SafeGet<bool>(m, "normalMap", IsNormalMapEnabled()));
        SetDitheringEnabled(JsonManager::SafeGet<bool>(m, "dithering", IsDitheringEnabled()));
        SetDitheringScale(JsonManager::SafeGet<float>(m, "ditheringScale", GetDitheringScale()));
        SetAlphaCutoff(JsonManager::SafeGet<float>(m, "alphaCutoff", GetAlphaCutoff()));

        // 頂点アニメーション（キーが無い旧データは「動かさない」のまま）
        const int animType = JsonManager::SafeGet<int>(m, "vertexAnimation", static_cast<int>(GetVertexAnimation()));
        if (animType >= static_cast<int>(VertexAnimationType::None) && animType <= static_cast<int>(VertexAnimationType::Fish)) {
            SetVertexAnimation(static_cast<VertexAnimationType>(animType));
        }
        SetVertexAnimStrength(JsonManager::SafeGet<float>(m, "vertexAnimStrength", GetVertexAnimStrength()));
        SetVertexAnimSpeed(JsonManager::SafeGet<float>(m, "vertexAnimSpeed", GetVertexAnimSpeed()));
        SetTranslucency(JsonManager::SafeGet<float>(m, "translucency", GetTranslucency()));
        SetRayReflectionEnabled(JsonManager::SafeGet<bool>(m, "rayReflection", IsRayReflectionEnabled()));
        SetTwoSided(JsonManager::SafeGet<bool>(m, "twoSided", false));
        SetReceivesDecals(JsonManager::SafeGet<bool>(m, "receivesDecals", true));
        SetReceivesRain(JsonManager::SafeGet<bool>(m, "receivesRain", true));
    }

} // namespace CoreEngine
