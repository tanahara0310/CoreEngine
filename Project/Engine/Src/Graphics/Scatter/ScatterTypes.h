#pragma once

#include "Graphics/Terrain/TerrainSurface.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace CoreEngine
{
    /// @brief 大量配置の 1 個（GPU と同じ並び。32 バイト）
    /// @details 向きは四元数 (x, y, z, w) を 16 ビットの符号付きの正規化で 2 つずつ詰める。
    ///          大きさは 3 軸とも同じ。種の番号は個体ごとの乱数の元
    struct ScatterInstance
    {
        Vector3 position{};          ///< 根元の位置（ワールド）[m]
        uint32_t rotationXY = 0;     ///< 四元数の x（下位 16 ビット）と y（上位 16 ビット）
        uint32_t rotationZW = 0;     ///< 四元数の z（下位 16 ビット）と w（上位 16 ビット）
        float scale = 1.0f;          ///< 大きさ
        uint32_t typeVariant = 0;    ///< 下位 16 ビットが種類、次の 8 ビットが種類の中のモデル、上位 8 ビットが印
        uint32_t seed = 0;           ///< 種の番号

        uint32_t GetType() const { return typeVariant & 0xFFFFu; }
        uint32_t GetVariant() const { return (typeVariant >> 16) & 0xFFu; }

        /// @brief 四元数 (x, y, z, w) を詰める
        void SetRotation(float x, float y, float z, float w);

        /// @brief 詰めた四元数を (x, y, z, w) で取り出す（長さ 1 に直す）
        void GetRotation(float& x, float& y, float& z, float& w) const;

        /// @brief ワールド行列（行ベクトルの規約。GPU の ScatterBuildWorld と同じ）
        Matrix4x4 BuildWorldMatrix() const;
    };
    static_assert(sizeof(ScatterInstance) == 32, "ScatterInstance は GPU の ScatterInstance と同じ 32 バイト");

    /// @brief 種類と種類の中のモデルの番号を詰める
    constexpr uint32_t PackScatterTypeVariant(uint32_t type, uint32_t variant)
    {
        return (type & 0xFFFFu) | ((variant & 0xFFu) << 16);
    }

    /// @brief 大量配置の個体の当たりの形
    enum class ScatterCollision : int32_t
    {
        None = 0,  ///< 当たらない
        Capsule,   ///< 幹（モデルの下の方の頂点）に合わせた立てたカプセル
        Box,       ///< モデルの外接箱
        Mesh,      ///< いちばん簡単な LOD の三角形（多ければ減らす）
    };

    /// @brief 当たりの形の名前（ScatterCollision の並び）
    inline constexpr const char* kScatterCollisionNames[] = { "なし", "カプセル", "箱", "形のまま" };

    /// @brief 大量配置の種類 1 つ（同じ置き方で置くモデルの組）
    struct ScatterType
    {
        /// @brief 種類の中のモデルの数の上限
        static constexpr size_t kMaxModels = 16;

        bool enabled = true;
        std::string name;
        std::vector<std::string> models;  ///< モデルのパス（`Application/Assets/…`。同じ割合で選ぶ）
        float density = 4.0f;             ///< 100m² あたりの数（間隔の格子に 1 つずつより多くは置けない）
        float spacing = 2.0f;             ///< 置く格子の間隔 [m]（個体どうしはおおむねこれより離れる）
        float scaleMin = 0.8f;            ///< 大きさの下限
        float scaleMax = 1.2f;            ///< 大きさの上限
        uint32_t seed = 1;                ///< 乱数の種

        /// @name 置く場所の規則（地形の上で使う。地形の地表の規則と同じ範囲＋ぼかし）
        /// @{
        TerrainSurfaceRange slope{ false, 0.0f, 30.0f, 5.0f };         ///< 傾き [度]
        TerrainSurfaceRange height{ false, 0.0f, 100.0f, 5.0f };       ///< 高さ [m]（オブジェクトの位置の Y から）
        TerrainSurfaceRange concavity{ false, 0.5f, 100.0f, 0.5f };    ///< 凹み [m]（周りの平均より低い分）
        int32_t material = 0;                                          ///< 重みを見る地表の材質の枠
        TerrainSurfaceRange materialWeight{ false, 0.5f, 1.0f, 0.2f }; ///< その材質の重み（0〜1）
        bool noise = false;                                            ///< まだらに置く
        float noiseScale = 30.0f;                                      ///< まだらの大きさ [m]
        float noiseCoverage = 0.5f;                                    ///< まだらが覆う割合
        float noiseFeather = 0.1f;                                     ///< まだらの縁のぼかし
        int32_t noiseSeed = 1;                                         ///< まだらの種
        /// @}

        /// @name 遠く（閾値は個体ごとに 0.6〜1.4 倍ずらす）
        /// @{
        float drawDistance = 0.0f;  ///< 描く距離 [m]（0 なら限り無く描く）
        float minScreenSize = 0.3f; ///< 画面の大きさの下限（外接球の直径の、画面の高さに対する割合 [%]。0 なら消さない）
        float lod1ScreenSize = 4.0f;  ///< 画面の大きさがこれ未満なら LOD1 で描く [%]（モデルに LOD があるときだけ）
        float lod2ScreenSize = 2.0f;  ///< 画面の大きさがこれ未満なら LOD2 で描く [%]
        /// @}

        /// @name 影と当たり
        /// @{
        bool castShadow = true;                           ///< レイトレーシングの影を落とす（カメラから r.Scatter.RT.Distance まで）
        ScatterCollision collision = ScatterCollision::None; ///< 当たりの形
        float clearGrassRadius = 0.0f;                    ///< 下の地形の草を刈る半径 [m]（大きさ 1 のとき。0 なら刈らない）
        /// @}

        /// @name 置き方
        /// @{
        float edgeScale = 1.0f;     ///< 規則の端（置く確からしさが 0 に近い所）での大きさの倍率
        float alignToSlope = 0.0f;  ///< 地面の傾きに沿わせる割合（0 で真上、1 で地面の法線）
        float tilt = 0.0f;          ///< 乱数で傾ける最大の角度 [度]
        float sink = 0.0f;          ///< 地面へ沈める深さ [m]
        /// @}

        json ToJson() const;
        static ScatterType FromJson(const json& node);

        /// @brief 欄の値を使える範囲に収めた写し
        ScatterType Clamped() const;
    };

    /// @brief `.scatterdata` の中身（置いた個体と、手で消した・置いた分）
    struct ScatterData
    {
        uint64_t inputHash = 0;                 ///< 置いたときの入力（種類・地面）のハッシュ
        std::vector<ScatterInstance> instances; ///< 規則で置いた個体（区画・種類の順）
        std::vector<uint32_t> excludedSeeds;    ///< 手で消した個体の種の番号
        std::vector<ScatterInstance> manual;    ///< 手で置いた個体
    };

    /// @brief `.scatterdata`（zstd で圧縮した ScatterData）の読み書き
    namespace ScatterDataFile
    {
        bool Write(const std::filesystem::path& path, const ScatterData& data);
        bool Read(const std::filesystem::path& path, ScatterData& data);
    }

    /// @brief 乱数の混ぜ方（GPU の ScatterHash と同じ）
    uint32_t ScatterHash(uint32_t value);

    /// @brief 2 つの値を混ぜた乱数
    uint32_t ScatterHash(uint32_t a, uint32_t b);

    /// @brief 乱数を [0, 1) にする
    float ScatterHashToUnit(uint32_t hash);
}
