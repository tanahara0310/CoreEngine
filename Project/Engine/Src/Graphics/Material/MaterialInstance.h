#pragma once

#include "MaterialBase.h"
#include "Math/MathCore.h"
#include "MaterialConstants.h"
#include "externals/nlohmann/single_include/nlohmann/json.hpp"

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief 1つのマテリアルのGPU定数バッファを保持するクラス（PBR専用）
    /// @note glTF 準拠の「ファクター × テクスチャ」乗算方式。
    ///       Metallic / Roughness / EmissiveFactor はテクスチャと乗算されるファクター値。
    class MaterialInstance : public MaterialBase<MaterialConstants> {
    public:
        /// @brief GPU 定数バッファの領域をプールから借りて既定値を書く
        void Initialize(GraphicsCore& graphics);

        // ===== Base Color =====
        /// @brief ベースカラーファクターを設定（ベースカラーテクスチャと乗算される）
        void SetColor(const Vector4& color) { materialData_.color = color; Upload(); }
        Vector4 GetColor() const { return materialData_.color; }

        // ===== Lighting =====
        /// @brief ライティング有効/無効 (false=アンリット, true=PBR)
        void SetLightingEnabled(bool enable) { materialData_.enableLighting = static_cast<int32_t>(enable); Upload(); }
        bool IsLightingEnabled() const { return materialData_.enableLighting != 0; }

        // ===== UV Transform =====
        void SetUVTransform(const Matrix4x4& uvTransform) { materialData_.uvTransform = uvTransform; Upload(); }
        Matrix4x4 GetUVTransform() const { return materialData_.uvTransform; }

        // ===== PBR Factors =====
        /// @brief 金属性ファクター（MRテクスチャのBチャネルと乗算）
        void SetMetallic(float metallic)   { materialData_.metallic = metallic; Upload(); }
        float GetMetallic() const          { return materialData_.metallic; }
        /// @brief 粗さファクター（MRテクスチャのGチャネルと乗算）
        void SetRoughness(float roughness) { materialData_.roughness = roughness; Upload(); }
        float GetRoughness() const         { return materialData_.roughness; }
        /// @brief AOマップ適用強度 (0=AOマップ無効, 1=フル適用)
        void SetOcclusionStrength(float strength) { materialData_.occlusionStrength = strength; Upload(); }
        float GetOcclusionStrength() const        { return materialData_.occlusionStrength; }
        /// @brief エミッシブファクター（エミッシブテクスチャと乗算）
        void SetEmissiveFactor(const Vector3& factor) { materialData_.emissiveFactor = factor; Upload(); }
        Vector3 GetEmissiveFactor() const             { return materialData_.emissiveFactor; }

        // ===== Normal Map =====
        /// @brief 法線マップ使用フラグ（法線は乗算合成できないためフラグで制御）
        void SetNormalMapEnabled(bool enable)    { materialData_.useNormalMap = static_cast<int32_t>(enable); Upload(); }
        bool IsNormalMapEnabled() const          { return materialData_.useNormalMap != 0; }

        // ===== Alpha Dithering =====
        void SetDitheringEnabled(bool enable) { materialData_.enableDithering = static_cast<int32_t>(enable); Upload(); }
        bool IsDitheringEnabled() const       { return materialData_.enableDithering != 0; }
        void SetDitheringScale(float scale)   { materialData_.ditheringScale = scale; Upload(); }
        float GetDitheringScale() const       { return materialData_.ditheringScale; }

        // ===== Alpha Cutoff (discard しきい値) =====
        void SetAlphaCutoff(float cutoff)     { materialData_.alphaCutoff = cutoff; Upload(); }
        float GetAlphaCutoff() const          { return materialData_.alphaCutoff; }

        // ===== 頂点アニメーション（Shaders/Include/Object/VertexAnimation.hlsli） =====
        /// @brief 頂点アニメーションの種類（モデルが TEXCOORD_1 / TEXCOORD_2 の値を持つときだけ動く）
        void SetVertexAnimation(VertexAnimationType type) { materialData_.vertexAnimation = static_cast<int32_t>(type); Upload(); }
        VertexAnimationType GetVertexAnimation() const { return static_cast<VertexAnimationType>(materialData_.vertexAnimation); }
        /// @brief 振幅の倍率（1 = モデル作成時の想定）
        void SetVertexAnimStrength(float strength) { materialData_.vertexAnimStrength = strength; Upload(); }
        float GetVertexAnimStrength() const        { return materialData_.vertexAnimStrength; }
        /// @brief 速さの倍率（1 = 既定の周期）
        void SetVertexAnimSpeed(float speed) { materialData_.vertexAnimSpeed = speed; Upload(); }
        float GetVertexAnimSpeed() const     { return materialData_.vertexAnimSpeed; }

        // ===== 透け（Shaders/Include/Lighting/Translucency.hlsli） =====
        /// @brief 透け（0〜1。裏から当たる光が抜けて見える。G バッファへ書く材質だけで効き、金属度より先に使う）
        void SetTranslucency(float value) { materialData_.translucency = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value); Upload(); }
        float GetTranslucency() const     { return materialData_.translucency; }

        // ===== 物の映り込み（Shaders/Object/RayReflection.Surface.hlsl） =====
        /// @brief まわりの物を鏡として映すか（標準のシェーダーの半透明の物で、r.RTReflection.Enabled が入のときだけ効く）
        void SetRayReflectionEnabled(bool enable) { rayReflection_ = enable; }
        bool IsRayReflectionEnabled() const       { return rayReflection_; }

        // ===== 両面 =====
        /// @brief 裏の面も描くか（法線は見ている側へ向ける）
        void SetTwoSided(bool enable) { twoSided_ = enable; UpdateSurfaceFlags(); }
        bool IsTwoSided() const       { return twoSided_; }
        /// @brief 材質の設定によらず両面で描く（保存しない）
        void SetForcedTwoSided(bool force) { forcedTwoSided_ = force; UpdateSurfaceFlags(); }
        /// @brief 両面で描いているか（材質の設定か、SetForcedTwoSided）
        bool IsDrawnTwoSided() const  { return twoSided_ || forcedTwoSided_; }

        // ===== デカール =====
        /// @brief デカール（汚れ・ひび・ポスターなど）を貼らせるか
        void SetReceivesDecals(bool enable) { receivesDecals_ = enable; UpdateSurfaceFlags(); }
        bool ReceivesDecals() const         { return receivesDecals_; }

        // ===== 雨 =====
        /// @brief 雨で濡らすか（雨の部品があるシーンだけで効く）
        void SetReceivesRain(bool enable) { receivesRain_ = enable; UpdateSurfaceFlags(); }
        bool ReceivesRain() const         { return receivesRain_; }

        // ===== 布 =====
        /// @brief 毎フレーム形が変わる面にする（デカールを貼らせず、雨では面の向きによらず濡らす。保存しない）
        void SetDeforming(bool deforming) { deforming_ = deforming; UpdateSurfaceFlags(); }

        // ===== Serialization =====
        /// @brief マテリアルパラメータを JSON に書き出す
        nlohmann::json ToJson() const;

        /// @brief JSON からマテリアルパラメータを復元する
        /// @note 旧フォーマットのキー（"ao"）も読み替えて互換を維持する
        void FromJson(const nlohmann::json& j);

    private:
        /// @brief 面の印を定数バッファへ書く
        void UpdateSurfaceFlags()
        {
            materialData_.surfaceFlags = (IsDrawnTwoSided() ? kMaterialTwoSided : 0u)
                | (receivesDecals_ ? 0u : kMaterialRejectDecals)
                | (receivesRain_ ? 0u : kMaterialRejectRain)
                | (deforming_ ? kMaterialDeforming : 0u);
            Upload();
        }

        bool rayReflection_ = false;
        bool twoSided_ = false;
        bool forcedTwoSided_ = false;
        bool receivesDecals_ = true;
        bool receivesRain_ = true;
        bool deforming_ = false;
    };

} // namespace CoreEngine
