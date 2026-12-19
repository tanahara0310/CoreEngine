#pragma once

#include "Graphics/RHI/Resource/GpuResource.h"
#include "../PostEffectComputeBase.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/PostEffect/Graph/PostEffectGraphBuilder.h" // PostEffectPassContext
#include "Graphics/Pipeline/CustomShaderPipeline.h"
#include <array>
#include <cstdint>


namespace CoreEngine
{
/// @brief 太陽のレンズフレア（光のにじみ・ゴースト・光芒・輪）
/// @details 太陽の近くの明るさを段ごとにぼかして画面へ散らし、見えている太陽の明るさに比例したゴーストと光芒を足す。CVar "r.LensFlare.*"。
class LensFlare : public PostEffectComputeBase {
public:
    /// @brief にじみの段の数（1/2 から 1/128 まで）
    static constexpr int kGlareLevelCount = 7;

    /// @brief 全パスで共通の定数（HLSL の LensFlareParams と同じ並び）
    struct LensFlareConstants {
        float sunUv[2] = { 0.5f, 0.5f }; ///< 太陽のスクリーン UV
        float sunRadius = 0.0f;          ///< 太陽の視半径（画面の高さを 1 とした長さ）
        float sunValid = 0.0f;           ///< 1 = 太陽がカメラの前にある

        float aspect = 1.0f;             ///< 画面の幅 / 高さ
        float threshold = 20.0f;         ///< 光を拾う明るさの閾値（HDR）
        float softKnee = 0.5f;           ///< 閾値付近のなめらかさ
        float sourceRadius = 6.0f;       ///< 光を拾う範囲（太陽の半径の倍数）

        uint32_t screenSize[2] = { 1, 1 }; ///< フル解像度
        uint32_t sourceSize[2] = { 1, 1 }; ///< にじみの源の解像度

        float glareIntensity = 0.0f;     ///< にじみの強さ（散らす光の割合）
        float glareNorm = 1.0f;          ///< にじみの段の重みの和の逆数
        float historyReset = 1.0f;       ///< 1 = 太陽の明るさの平均を捨てて測り直す
        float intensity = 1.0f;          ///< 全体の強さ

        float ghostIntensity = 0.0f;     ///< ゴーストの強さ
        float ghostSize = 1.0f;          ///< ゴーストの大きさの倍率
        float ghostFringe = 0.0f;        ///< ゴーストの縁の色ずれ
        float apertureBlades = 6.0f;     ///< 絞り羽根の枚数

        float apertureRotation = 0.0f;   ///< 絞りの回転 [rad]
        float starburstIntensity = 0.0f; ///< 光芒の強さ
        float starburstLength = 0.3f;    ///< 光芒の長さ（画面の高さを 1 とした長さ）
        float starburstWidth = 0.001f;   ///< 光芒の太さ（画面の高さを 1 とした長さ）

        float haloIntensity = 0.0f;      ///< 太陽を囲む輪の強さ
        float haloRadius = 0.3f;         ///< 輪の半径（画面の高さを 1 とした長さ）
        float haloWidth = 0.02f;         ///< 輪の幅（画面の高さを 1 とした長さ）
        float ghostPolygon = 0.0f;       ///< ゴーストの形（0 で丸、1 で絞りの多角形）

        float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f }; ///< 全体の色
    };

    static constexpr Cb::Field kLensFlareConstantsFields[] = {
        CB_FIELD(LensFlareConstants, sunUv), CB_FIELD(LensFlareConstants, sunRadius),
        CB_FIELD(LensFlareConstants, sunValid), CB_FIELD(LensFlareConstants, aspect),
        CB_FIELD(LensFlareConstants, threshold), CB_FIELD(LensFlareConstants, softKnee),
        CB_FIELD(LensFlareConstants, sourceRadius), CB_FIELD(LensFlareConstants, screenSize),
        CB_FIELD(LensFlareConstants, sourceSize), CB_FIELD(LensFlareConstants, glareIntensity),
        CB_FIELD(LensFlareConstants, glareNorm), CB_FIELD(LensFlareConstants, historyReset),
        CB_FIELD(LensFlareConstants, intensity), CB_FIELD(LensFlareConstants, ghostIntensity),
        CB_FIELD(LensFlareConstants, ghostSize), CB_FIELD(LensFlareConstants, ghostFringe),
        CB_FIELD(LensFlareConstants, apertureBlades), CB_FIELD(LensFlareConstants, apertureRotation),
        CB_FIELD(LensFlareConstants, starburstIntensity), CB_FIELD(LensFlareConstants, starburstLength),
        CB_FIELD(LensFlareConstants, starburstWidth), CB_FIELD(LensFlareConstants, haloIntensity),
        CB_FIELD(LensFlareConstants, haloRadius), CB_FIELD(LensFlareConstants, haloWidth),
        CB_FIELD(LensFlareConstants, ghostPolygon), CB_FIELD(LensFlareConstants, tint),
    };
    CB_VERIFY_LAYOUT(LensFlareConstants, kLensFlareConstantsFields);
    CB_BIND_HLSL(LensFlareConstants, kLensFlareConstantsFields, "LensFlareParams");
    static_assert(sizeof(LensFlareConstants) == 128, "LensFlareConstants は HLSL の LensFlareParams と同じ 128 バイト");

    /// @brief にじみの段を 1 つ下げる・上げるパスの定数（HLSL の LensFlareGlareStep と同じ並び）
    struct GlareStepConstants {
        uint32_t outputSize[2] = { 1, 1 }; ///< 出力の解像度
        uint32_t inputSize[2] = { 1, 1 };  ///< 入力（上るときは下の段）の解像度
        float tail = 1.0f;                 ///< 上るときに下の段へ掛ける重み
        float pad[3] = {};
    };

    static constexpr Cb::Field kGlareStepConstantsFields[] = {
        CB_FIELD(GlareStepConstants, outputSize), CB_FIELD(GlareStepConstants, inputSize),
        CB_FIELD(GlareStepConstants, tail), CB_FIELD(GlareStepConstants, pad),
    };
    CB_VERIFY_LAYOUT(GlareStepConstants, kGlareStepConstantsFields);
    CB_BIND_HLSL(GlareStepConstants, kGlareStepConstantsFields, "LensFlareGlareStep");

public:
    LensFlare() = default;
    ~LensFlare() = default;

    /// @brief ImGuiでパラメータを調整
    void DrawImGui() override;

    /// @brief HDR の明るさに対して効くので SceneHDR 段
    PostEffectStage GetStage() const override { return PostEffectStage::SceneHDR; }

    /// @brief 今フレームのビューと太陽の向きから、太陽のスクリーン位置と画面上の大きさを求める
    void PrepareFrame(const PostEffectFrameContext& ctx) override;

    /// @brief 太陽の光を拾う範囲が画面にかかっているフレームだけ使う
    bool IsActiveThisFrame() const override { return sunNearScreen_; }

    /// @brief 源と測定 → にじみの下り 6 段 → 上り 6 段 → 合成 をグラフへ積む
    void BuildPasses(PostEffectGraphBuilder& builder) override;

protected:
    /// @brief 有効/無効は CVar "r.<Effect>.Enabled" が保持する
    CVar<bool>* GetEnabledCVar() const override;

    std::string  GetEffectName()        const override { return "LensFlare"; }
    /// @note 基底が組む 1 本目の CS。合成パスとして使う
    std::wstring GetComputeShaderPath() const override { return L"LensFlareComposite.CS.hlsl"; }
    void OnConfigureRootSignature(RootSignatureConfig& config) override;
    void OnCreateResources() override;

private:
    /// @brief CVar と今フレームの太陽の位置から定数を組み立てる
    LensFlareConstants BuildConstants() const;

    /// @brief 源（1/2 解像度）を作り、見えている太陽の明るさを測る
    void RecordSource(const PostEffectPassContext& context);

    /// @brief にじみの段を 1 つ下げる
    void RecordGlareDown(const PostEffectPassContext& context, int level);

    /// @brief にじみの段を 1 つ上げる
    void RecordGlareUp(const PostEffectPassContext& context, int level);

    /// @brief 合成
    void RecordComposite(const PostEffectPassContext& context);

    /// @brief 見えている太陽の明るさを書く 1x1 のテクスチャを作る
    bool CreateSunMeasureTarget();

private:
    float sunUv_[2] = { 0.5f, 0.5f };
    float sunValid_ = 0.0f;
    float sunRadius_ = 0.0f;
    bool sunNearScreen_ = false;
    bool historyReset_ = true;
    uint64_t lastBuiltFrame_ = 0;

    /// BuildPasses が決めた今フレームの定数（記録のたびに UploadRing へ置く）
    LensFlareConstants frameConstants_{};

    std::array<uint32_t, kGlareLevelCount> levelWidth_{};
    std::array<uint32_t, kGlareLevelCount> levelHeight_{};

    /// 見えている太陽の明るさ（1x1・前のフレームの値と混ぜる）
    GpuResource sunMeasure_;
    DescriptorHandle sunMeasureSrvHandle_{};
    DescriptorHandle sunMeasureUavHandle_{};

    CustomShaderPipeline sourcePipeline_{};
    CustomShaderPipeline measurePipeline_{};
    CustomShaderPipeline glareDownPipeline_{};
    CustomShaderPipeline glareUpPipeline_{};
    bool internalPipelinesReady_ = false;
};
}
