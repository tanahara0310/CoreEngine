#pragma once

#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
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

        json ToJson() const;
        static ScatterType FromJson(const json& node);

        /// @brief 欄の値を使える範囲に収めた写し
        ScatterType Clamped() const;
    };

    /// @brief 乱数の混ぜ方（GPU の ScatterHash と同じ）
    uint32_t ScatterHash(uint32_t value);

    /// @brief 2 つの値を混ぜた乱数
    uint32_t ScatterHash(uint32_t a, uint32_t b);

    /// @brief 乱数を [0, 1) にする
    float ScatterHashToUnit(uint32_t hash);
}
