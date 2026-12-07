#include "pch.h"
#include "WaterCVars.h"

namespace CoreEngine
{
    namespace WaterCVars
    {
        // 命名は "r.Water.<グループ>.<名前>"（CVar ツリーがドット区切りで階層化する）。

        // ---- 描画 ----
        // ★PSO 構築時に一度だけ読まれる（起動時固定）★
        // 水面 PSO の RT 枚数と WaterSurfacePass の OMSetRenderTargets 枚数を
        // 同時に切り替えるためのフラグ。実行中に変えても PSO は再構築されない。
        CVar<bool> WriteMotionVector{ "r.Water.WriteMotionVector", true,
            "水面が SV_TARGET1 へモーションベクターを書く（TAA の再投影用。起動時に確定）" };

        // ---- 岸 ----
        CVar<bool> ShoreFineMesh{ "r.Water.Shore.FineMesh", true,
            "カメラの周りの範囲（海底の高さを測る範囲）を細かい格子で描き、短い波まで形に入れる（FFTOcean 専用）" };
        CVar<int> MeshRingCount{ "r.Water.Lod.RingCount", 4,
            "細かい格子の外を、段ごとに 2 倍の間隔の格子の輪で囲む数（0 = 囲まない。輪の間隔が水面全体の格子の間隔に届いたら止める。カメラの近くを細かく描くときだけ）",
            CVarRange{ 0.0f, 4.0f } };
        CVar<float> ShoreRunupHeight{ "r.Water.Shore.RunupHeight", 0.8f,
            "砕けた波が浜を駆け上がる勢いの高さの平均 [m]（急な浜で届く高さ。緩い浜は上がる時間の上限で止まり低くなる。0 = 駆け上がらない。岸の細かい格子と海の範囲マップが要る）",
            CVarRange{ 0.0f, 3.0f } };
        CVar<float> ShoreWaveHeight{ "r.Water.Shore.WaveHeight", 0.4f,
            "沖から岸へ寄せる波の、水深 12m での高さの平均 [m]。海況「穏やかな入り江」（60m より長い波の高さ 0.4m）のときの値で、60m より長い波の高さに比例して変わる（水深 12m で砕ける高さまで。0 = 寄せる波なし。海の範囲マップが要る）",
            CVarRange{ 0.0f, 3.0f } };

        // ---- 海底の高さ ----
        CVar<int> SeabedRefreshFrames{ "r.Water.Seabed.RefreshFrames", 4,
            "カメラの周りの海底の高さを、何フレームに分けて測り直すか（1 = 毎フレーム全部。範囲が動いたフレームは全部測る）",
            CVarRange{ 1.0f, 16.0f } };

        // ---- 海の範囲マップ ----
        CVar<bool> SeaMapEnabled{ "r.Water.SeaMap.Enabled", true,
            "水面の範囲全体の水深と上の物までの高さをレイトレーシングで測り、陸の下・浅瀬・桟橋の下で波を弱める" };
        CVar<int> SeaMapResolution{ "r.Water.SeaMap.Resolution", 2048,
            "海の範囲マップの長い辺のテクセル数（細かいほど岸の形に沿う）", CVarRange{ 256.0f, 4096.0f } };

        // ---- 濡れ跡 ----
        CVar<bool> WetnessEnabled{ "r.Water.Wetness.Enabled", true,
            "水面が下がったあと、水に浸かっていた面を濡れた見た目（暗く・なめらか）にする" };
        CVar<float> WetnessDrySeconds{ "r.Water.Wetness.DrySeconds", 60.0f,
            "水から出た面の濡れ具合が 1/e になるまでの時間 [s]", CVarRange{ 1.0f, 3600.0f } };

        // ---- 泡 ----
        CVar<bool> FoamPatternTexture{ "r.Water.Foam.PatternTexture", true,
            "泡の網目を泡の模様の画像（大小の穴と膜が残る網目）で描く（切るとボロノイの網目）" };

        // ---- 波紋 ----
        CVar<bool> RippleEnabled{ "r.Water.Ripple.Enabled", true,
            "物が落ちた所や水を進む物の周りに、カメラの前に置いた格子で波紋を広げる" };
        CVar<float> RippleDamping{ "r.Water.Ripple.Damping", 0.4f,
            "波紋の振幅が 1/e になるまでの時間の逆数 [1/s]（大きいほど早く消える）", CVarRange{ 0.0f, 5.0f } };
        CVar<bool> RippleShore{ "r.Water.Ripple.Shore", true,
            "海の範囲マップで陸と水の中の物を壁にし、波紋を跳ね返す（緩い浜では吸い込む）。地図はレイトレーシングで測る" };
        CVar<bool> RippleMovingFootprint{ "r.Water.Ripple.MovingFootprint", true,
            "横へ速く動く物が押しのけている形を、描く水面の高さから除く（切ると速い物の真下に盛り上がりが残る）" };

        // ---- コースティクス ----
        CVar<int> CausticsBackend{ "r.Water.Caustics.Backend", 0,
            "生成方式（0: レイトレーシング / 1: スクリーンスペース。SS は Gerstner 専用）",
            CVarRange{}, CVarFlags::NoUI };
        CVar<float> CausticsIntensity{ "r.Water.Caustics.Intensity", 0.35f,
            "コースティクスの強さ（スクリーンスペース方式だけ。1.0 = 物理値）", CVarRange{ 0.0f, 4.0f } };
        CVar<float> CausticsDepthAttenuation{ "r.Water.Caustics.DepthAttenuation", 1.5f,
            "深さによる減衰（スクリーンスペース方式だけ）", CVarRange{ 0.0f, 8.0f } };
        CVar<float> CausticsCurvatureScale{ "r.Water.Caustics.CurvatureScale", 1.5f,
            "波面の曲がりによる集光の倍率（スクリーンスペース方式だけ）", CVarRange{ 0.0f, 8.0f } };
        CVar<float> CausticsSurfaceSampleRadius{ "r.Water.Caustics.SurfaceSampleRadius", 0.35f,
            "水面を調べる半径 [m]（スクリーンスペース方式だけ）", CVarRange{ 0.01f, 4.0f } };
        CVar<float> CausticsReceiverNormalStrength{ "r.Water.Caustics.ReceiverNormalStrength", 1.0f,
            "受ける面の向きの効き方（スクリーンスペース方式だけ）", CVarRange{ 0.0f, 2.0f } };
        CVar<float> CausticsAlignmentPower{ "r.Water.Caustics.AlignmentPower", 6.0f,
            "集光の線の鋭さ（スクリーンスペース方式だけ）", CVarRange{ 0.1f, 16.0f } };
        CVar<bool> CausticsHalfResolution{ "r.Water.Caustics.HalfResolution", true,
            "レイトレーシングのコースティクスを画面の 2×2 の画素につき 1 本だけ撃ち、ライティングが同じ面の画素だけで引き伸ばす（切ると全画素）" };

        // ---- DXR 屈折 ----
        CVar<float> RefractionMaxOffsetPixels{ "r.Water.Refraction.MaxOffsetPixels", 0.0f,
            "屈折先のスクリーン再投影ずれ量の上限 [px]（0 = 無制限＝物理的に正しい RT 屈折）",
            CVarRange{ 0.0f, 64.0f } };
        CVar<bool> RefractionHalfResolution{ "r.Water.Refraction.HalfResolution", true,
            "屈折のレイを画面の 2×2 の画素につき 1 本だけ撃ち、水面が深度の近い画素だけで引き伸ばす（切ると全画素）" };

        // ---- DXR 反射 ----
        CVar<bool> ReflectionHalfResolution{ "r.Water.Reflection.HalfResolution", true,
            "反射のレイと水面の影のレイを画面の 2×2 の画素につき 1 本だけ撃ち、水面が引き伸ばす（切ると全画素）" };
    }
}
