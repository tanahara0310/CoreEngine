#ifndef LIGHT_STRUCTURES_HLSLI
#define LIGHT_STRUCTURES_HLSLI

/// @brief ディレクショナルライトの構造体
struct DirectionalLightData
{
    float4 color;        // ライトの色
    float3 direction;    // ライトの方向
    float intensity;     // 輝度
    bool enabled;        // 有効フラグ
    float3 padding;      // パディング
};

/// @brief ライトの種類（C++ 側 LightType と一致）
static const uint kLightTypePoint = 1u;
static const uint kLightTypeSpot = 2u;
static const uint kLightTypeArea = 3u;

/// @brief LocalLight::flags のうち、種類が入っている所
static const uint kLocalLightTypeMask = 3u;
/// @brief LocalLight::flags: 影を落とす
static const uint kLocalLightCastsShadow = 4u;
/// @brief LocalLight::flags: 前のフレームから、位置・向き・形のどれかが変わった
static const uint kLocalLightMoved = 8u;

/// @brief 点光源・スポット・エリアのライト 1 灯（C++ 側 LocalLightData と一致させる）
struct LocalLight
{
    float3 position;            // 光源の中心 [m]
    float range;                // 届く距離 [m]（0 = 使わない行）
    float3 color;               // 色 × 強さ（シェーダー単位。逆二乗を掛けると照度）
    uint flags;                 // kLocalLightTypeMask の種類と、kLocalLight* の印
    float3 direction;           // スポットの向き・エリアの発光面の法線（正規化済み）
    float cosOuter;             // スポットの外角の cos
    float3 right;               // エリアの発光面の右の向き（正規化済み）
    float cosInner;             // スポットの内角の cos
    float2 halfSize;            // エリアの発光面の幅と高さの半分 [m]
    float sourceRadius;         // 点光源・スポットの光る球の半径 [m]
    float volumetricScattering; // 霧を照らす強さの倍率
};

/// @brief ライトの種類（kLightType*）
uint LocalLightType(LocalLight light)
{
    return light.flags & kLocalLightTypeMask;
}

/// @brief ライトの数と、画面用のライトの格子の引き方（C++ 側 LightCounts と一致させる）
struct LightCounts
{
    uint directionalLightCount;
    uint gridLightCount;   // 画面用の格子に入っているライトの数（0 = 格子を読まない）
    uint gridDebugView;    // 1 = 画素の升に入っているライトの数を色で出す
    uint padding;
    uint3 gridSize;        // 升の数（横・縦・奥行き）
    float gridSliceScale;  // log2(奥行き) に掛けて段の番号にする値
    float2 gridTileScale;  // 画面の UV に掛けて升の番号にする値
    float gridSliceBias;   // 段の番号に足す値
    float padding2;
    float4 gridViewZ;      // dot(float4(ワールドの位置, 1), gridViewZ) = カメラからの奥行き [m]
    float4x4 gridViewProj; // 格子を作ったときの View * Projection
};

/// @brief 空の環境光の有効状態と強さ（C++ 側 DeferredLightingTechnique::SkyAmbientParams と一致させる）
struct SkyAmbientParams
{
    uint enabled;          // 1 = 空の環境光で照らす（大気が有効なフレームだけ）
    float scale;           // 空の輝度単位 → サーフェス光単位の変換係数
    uint specularEnabled;  // 1 = 空のキューブマップの映り込みを足す
    float padding;
};

#endif // LIGHT_STRUCTURES_HLSLI
