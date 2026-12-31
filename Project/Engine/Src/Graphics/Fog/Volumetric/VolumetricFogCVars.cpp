#include "pch.h"
#include "Graphics/Fog/Volumetric/VolumetricFogCVars.h"

namespace CoreEngine::VolumetricFogCVars
{
    CVar<bool> Enabled{
        "r.Fog.Volumetric.Enabled", false,
        "カメラの手前 Distance までの高さフォグを、光と影を持つ 3D の格子で計算する。"
        "r.Fog.Enabled が有効なときだけ効く" };

    CVar<float> Distance{
        "r.Fog.Volumetric.Distance", 150.0f,
        "格子が届く距離 [m]。その先は今の高さフォグの式で続ける",
        CVarRange{ 10.0f, 1000.0f } };

    CVar<int> GridPixelSize{
        "r.Fog.Volumetric.GridPixelSize", 12,
        "格子 1 つが覆う画面の大きさ [px]。小さいほど細かく重い",
        CVarRange{ 8.0f, 32.0f } };

    CVar<int> GridSizeZ{
        "r.Fog.Volumetric.GridSizeZ", 64,
        "奥行きの枚数。多いほど細かく重い",
        CVarRange{ 16.0f, 128.0f } };

    CVar<float> DepthDistribution{
        "r.Fog.Volumetric.DepthDistribution", 32.0f,
        "奥行きの分け方。大きいほど手前が細かく奥が厚い",
        CVarRange{ 1.0f, 128.0f } };

    CVar<Vector4> Albedo{
        "r.Fog.Volumetric.Albedo", Vector4{ 1.0f, 1.0f, 1.0f, 1.0f },
        "霧が光を散乱する割合（色）。灰色にすると霧が暗くなる（アルファは未使用）" };

    CVar<float> Anisotropy{
        "r.Fog.Volumetric.Anisotropy", 0.6f,
        "光の散る向きの偏り（位相関数の g）。大きいほど光源の方を向いたときだけ明るい。0 で全方向へ同じ",
        CVarRange{ -0.9f, 0.95f } };

    CVar<float> AmbientScale{
        "r.Fog.Volumetric.AmbientScale", 1.0f,
        "空の光への倍率（大気のあるシーンは面の空の環境光と同じ明るさに、さらにこの値を掛ける）",
        CVarRange{ 0.0f, 4.0f } };

    CVar<float> HistoryWeight{
        "r.Fog.Volumetric.HistoryWeight", 0.9f,
        "前のフレームの光を混ぜる量。大きいほど縞とざらつきが消えるが、動く影の追従が遅れる。0 で混ぜない",
        CVarRange{ 0.0f, 0.98f } };

    CVar<int> ShadowResolution{
        "r.Fog.Volumetric.ShadowResolution", 1024,
        "物の影に使う太陽から見た深さの画像の一辺の画素数。大きいほど細い物の影が出るが、レイの本数が 2 乗で増える"
        "（DXR 1.1 に対応した GPU だけ）",
        CVarRange{ 256.0f, 4096.0f } };

    CVar<float> ShadowCasterHeight{
        "r.Fog.Volumetric.ShadowCasterHeight", 200.0f,
        "太陽から見た深さの画像のレイを、霧の範囲よりどれだけ光源の側から撃つか [m]。範囲の外の高い物も霧に影を落とす",
        CVarRange{ 0.0f, 2000.0f } };

    CVar<int> ShadowUpdateInterval{
        "r.Fog.Volumetric.ShadowUpdateInterval", 2,
        "太陽から見た深さの画像を何フレームに 1 回撮り直すか。間のフレームは前に撮った画像を使う"
        "（光源・光の向き・霧の範囲が大きく変わったフレームはすぐ撮り直す）。1 で毎フレーム",
        CVarRange{ 1.0f, 8.0f } };

    CVar<bool> LocalLights{
        "r.Fog.Volumetric.LocalLights", true,
        "点光源・スポット・エリアライトが霧を照らす。物の影は r.ManyLights.VolumeShadow が付ける。"
        "ライトごとの強さは Light の「霧を照らす強さ」" };

    CVar<float> NoiseStrength{
        "r.Fog.Volumetric.NoiseStrength", 0.0f,
        "高さフォグの濃さにノイズでむらを付ける強さ。0 でむらなし。局所の霧（FogVolume）は自分の「ノイズの強さ」を使う",
        CVarRange{ 0.0f, 1.0f } };

    CVar<float> NoiseScale{
        "r.Fog.Volumetric.NoiseScale", 40.0f,
        "ノイズの模様が繰り返す一辺の長さ [m]。大きいほどむらが大きい（高さフォグと局所の霧で共通）",
        CVarRange{ 1.0f, 1000.0f } };

    CVar<float> NoiseWindScale{
        "r.Fog.Volumetric.NoiseWindScale", 1.0f,
        "ノイズの模様を風（r.Wind.Speed・r.Wind.Direction）で流す速さの倍率。1 で風と同じ速さ・0 で止める",
        CVarRange{ 0.0f, 4.0f } };

    CVar<int> DebugView{
        "r.Fog.Volumetric.DebugView", 0,
        "デバッグ表示。0 = なし、1 = 透過率、2 = 溜まった光、3 = 奥行きの何枚目か、"
        "4 = 格子の奥の端での影（雲の影 × 物の影）、5 = 太陽から見た深さの画像",
        CVarRange{ 0.0f, 5.0f }, CVarFlags::NoSave };
}
