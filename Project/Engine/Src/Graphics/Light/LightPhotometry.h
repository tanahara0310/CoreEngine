#pragma once

#include "Graphics/Light/Light.h"

namespace CoreEngine
{
    struct LightProfile;
}

/// @brief ライトの明るさと色を、部品に入れた値から求める
namespace CoreEngine::LightPhotometry
{
    /// @brief 色温度の光の色（リニア RGB。明るさは 1 にそろえる）
    /// @param kelvin 色温度 [K]（1700～20000 に収める）
    Vector3 ColorOfTemperature(float kelvin);

    /// @brief 色温度も掛けた、ライトの色
    Vector3 TintedColor(const Light& light);

    /// @brief 発光面・光る管を、正面から見た広さ [m2]（点光源・スポットの球は円の広さ）
    float EmitterArea(const Light& light);

    /// @brief 強さの単位を、種類の標準の単位（平行光源 = lx、点光源とスポット = cd、エリア = nt）へ直す倍率
    /// @param profile 使っている配光（無ければ nullptr）
    float ToStandardUnit(const Light& light, LightIntensityUnit unit, const LightProfile* profile);

    /// @brief 種類の標準の単位で表した強さ
    float StandardIntensity(const Light& light, const LightProfile* profile);
}
