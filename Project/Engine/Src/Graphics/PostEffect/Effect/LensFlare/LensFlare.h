#pragma once

#include "Graphics/RHI/Resource/GpuResource.h"
#include "../PostEffectComputeBase.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/PostEffect/Graph/PostEffectGraphBuilder.h" // PostEffectPassContext
#include "Graphics/Pipeline/CustomShaderPipeline.h"
#include "LensFlareOptics.h"
#include <array>
#include <cstdint>


namespace CoreEngine
{
/// @brief 太陽のレンズフレア（光のにじみ・ゴースト・光芒）
/// @details 太陽の近くの明るさを段ごとにぼかして画面へ散らす。ゴーストは実レンズの設計値で光線を追って形と色と明るさを決め、
///          光芒は絞り羽根の縁の回折の式で描く。どちらも見えている太陽の明るさに比例する。CVar "r.LensFlare.*"。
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
        uint32_t sourceSize[2] = { 1, 1 }; ///< にじみの源とゴーストの解像度

        float glareIntensity = 0.0f;     ///< にじみの強さ（散らす光の割合）
        float glareNorm = 1.0f;          ///< にじみの段の重みの和の逆数
        float historyReset = 1.0f;       ///< 1 = 太陽の明るさの平均を捨てて測り直す
        float intensity = 1.0f;          ///< 全体の強さ

        float ghostScale = 0.0f;         ///< ゴーストの倍率に掛ける値
        float apertureBlades = 5.0f;     ///< 絞り羽根の枚数
        float apertureRotation = 0.0f;   ///< 絞りの回転 [rad]
        float apertureRoundness = 0.0f;  ///< 羽根の丸み（0 = 直線、1 = 円）

        float sensorSize[2] = { 36.0f, 20.25f }; ///< 画面に当てるセンサーの大きさ [mm]
        float starburstScale = 0.0f;     ///< 光芒の明るさ（波長 [mm] を掛けて使う）
        float starburstCore = 0.2f;      ///< 光芒を太陽の近くで弱める半径 [mm]

        float starburstWidth = 0.1f;     ///< 光芒の付け根の太さ [mm]
        float starburstFan = 0.0f;       ///< 羽根の丸みで光芒が扇に広がる割合（距離に掛ける）
        uint32_t ghostCount = 0;         ///< ゴーストの数
        float pad0 = 0.0f;

        float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f }; ///< 全体の色
    };

    static constexpr Cb::Field kLensFlareConstantsFields[] = {
        CB_FIELD(LensFlareConstants, sunUv), CB_FIELD(LensFlareConstants, sunRadius),
        CB_FIELD(LensFlareConstants, sunValid), CB_FIELD(LensFlareConstants, aspect),
        CB_FIELD(LensFlareConstants, threshold), CB_FIELD(LensFlareConstants, softKnee),
        CB_FIELD(LensFlareConstants, sourceRadius), CB_FIELD(LensFlareConstants, screenSize),
        CB_FIELD(LensFlareConstants, sourceSize), CB_FIELD(LensFlareConstants, glareIntensity),
        CB_FIELD(LensFlareConstants, glareNorm), CB_FIELD(LensFlareConstants, historyReset),
        CB_FIELD(LensFlareConstants, intensity), CB_FIELD(LensFlareConstants, ghostScale),
        CB_FIELD(LensFlareConstants, apertureBlades), CB_FIELD(LensFlareConstants, apertureRotation),
        CB_FIELD(LensFlareConstants, apertureRoundness), CB_FIELD(LensFlareConstants, sensorSize),
        CB_FIELD(LensFlareConstants, starburstScale), CB_FIELD(LensFlareConstants, starburstCore),
        CB_FIELD(LensFlareConstants, starburstWidth), CB_FIELD(LensFlareConstants, starburstFan),
        CB_FIELD(LensFlareConstants, ghostCount), CB_FIELD(LensFlareConstants, pad0),
        CB_FIELD(LensFlareConstants, tint),
    };
    CB_VERIFY_LAYOUT(LensFlareConstants, kLensFlareConstantsFields);
    CB_BIND_HLSL(LensFlareConstants, kLensFlareConstantsFields, "LensFlareParams");
    static_assert(sizeof(LensFlareConstants) == 128, "LensFlareConstants は HLSL の LensFlareParams と同じ 128 バイト");

    /// @brief ゴーストの縁の数（色ごと）
    static constexpr int kGhostConstraintSlots = LensFlareOptics::kMaxGhosts * LensFlareOptics::kChannelCount
                                               * LensFlareOptics::kMaxConstraints;

    /// @brief ゴーストの定数（HLSL の LensFlareGhostParams と同じ並び）
    struct GhostConstants {
        Vector4 bound[LensFlareOptics::kMaxGhosts];     ///< xy = 外接円の中心（センサーの mm）、z = 半径 [mm]、w = 縁の数
        Vector4 color[LensFlareOptics::kMaxGhosts];     ///< rgb = 見えている太陽の明るさに掛ける倍率、w = 1 なら色ごとに形を求める
        Vector4 blur[LensFlareOptics::kMaxGhosts];      ///< xyz = 縁のぼけの楕円（半径の 2 乗の行列 xx・xy・yy）[mm^2]
        Vector4 matrix[kGhostConstraintSlots];          ///< [ゴースト][色][縁] の 2x2 の行列（行の順）
        Vector4 offset[kGhostConstraintSlots];          ///< xy = 定数の項、z = 1 なら絞りの多角形
    };

    static constexpr Cb::Field kGhostConstantsFields[] = {
        CB_FIELD(GhostConstants, bound), CB_FIELD(GhostConstants, color), CB_FIELD(GhostConstants, blur),
        CB_FIELD(GhostConstants, matrix), CB_FIELD(GhostConstants, offset),
    };
    CB_VERIFY_LAYOUT(GhostConstants, kGhostConstantsFields);
    CB_BIND_HLSL(GhostConstants, kGhostConstantsFields, "LensFlareGhostParams");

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

    /// @brief 源と測定 → にじみの下り 6 段 → 上り 6 段 → ゴースト → 合成 をグラフへ積む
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

    /// @brief ゴースト（1/2 解像度）を描く
    void RecordGhosts(const PostEffectPassContext& context);

    /// @brief 合成
    void RecordComposite(const PostEffectPassContext& context);

    /// @brief 太陽の位置と絞りが変わったときだけゴーストを求め直す
    void UpdateGhosts();

    /// @brief 見えている太陽の明るさを書く 1x1 のテクスチャを作る
    bool CreateSunMeasureTarget();

private:
    float sunUv_[2] = { 0.5f, 0.5f };
    float sunValid_ = 0.0f;
    float sunRadius_ = 0.0f;
    float sunAngularRadius_ = 0.0f;
    float sunDiskLuminanceScale_ = 0.0f;
    float exposureScale_ = 1.0f; ///< 今フレームの露出の倍率（exp2(EV)）
    bool sunNearScreen_ = false;
    bool historyReset_ = true;
    uint64_t lastBuiltFrame_ = 0;

    /// BuildPasses が決めた今フレームの定数（記録のたびに UploadRing へ置く）
    LensFlareConstants frameConstants_{};

    /// ゴーストの定数と、それを求めたときの入力
    GhostConstants ghostConstants_{};
    LensFlareOptics::Input ghostInput_{};
    float ghostIntensity_ = 0.0f;
    uint32_t ghostCount_ = 0;
    bool ghostsBuilt_ = false;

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
    CustomShaderPipeline ghostsPipeline_{};
    bool internalPipelinesReady_ = false;
};
}
