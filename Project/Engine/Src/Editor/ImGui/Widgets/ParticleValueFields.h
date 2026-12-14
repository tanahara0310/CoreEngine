#pragma once
#ifdef CORE_EDITOR
#include "Particle/Core/ParticleCurve.h"
#include <cfloat>

namespace CoreEngine::UI::Widgets
{
    /// @brief 粒の数の値の欄の決まりごと
    struct ParticleValueFieldSpec {
        float dragSpeed = 0.01f;     ///< 数をドラッグで変える速さ
        float minValue = -FLT_MAX;   ///< 数の下限（0 以上なら曲線の縦は 0〜1、負なら -1〜1）
        float maxValue = FLT_MAX;    ///< 数の上限
        const char* format = "%.2f"; ///< 数の書式
        const char* help = nullptr;  ///< ラベルの横の (?) に出す説明
        bool lifetimeAxis = true;    ///< 曲線の横が寿命なら true、放出元の周期なら false
    };

    /// @brief 粒の数の値の欄（右の ▾ で 定数・2 つの値の間・曲線・2 本の曲線の間 を切り替える）
    /// @details 曲線の形では、見本を押すと下に大きな曲線の欄と決まった形のボタンを開く
    /// @return 値が変わったら true
    bool ParticleValueField(const char* label, ParticleValue& value, const ParticleValueFieldSpec& spec);

    /// @brief 粒の色の値の欄の決まりごと
    struct ParticleColorFieldSpec {
        const char* help = nullptr;  ///< ラベルの横の (?) に出す説明
        bool lifetimeAxis = true;    ///< グラデーションの横が寿命なら true、放出元の周期なら false
    };

    /// @brief 粒の色の値の欄（右の ▾ で 1 色・2 色の間・グラデーション・2 本のグラデーションの間 を切り替える）
    /// @details 色は 1 を超えてよい（強さの欄で明るくする）。グラデーションの形では、帯を押すと下に編集を開く
    /// @return 値が変わったら true
    bool ParticleColorField(const char* label, ParticleColorValue& value, const ParticleColorFieldSpec& spec);

    /// @brief グラデーションの帯と、色のキー（下）・アルファのキー（上）を編集する欄
    /// @details キーをドラッグで動かし、キーの列か帯のダブルクリックで足し、上下へ引き抜いて消す（最後の 1 つは消さない）。
    ///          選んだキーの時間と色（アルファ）を帯の下で変える
    /// @return 値が変わったら true
    bool GradientEditor(const char* id, ParticleGradient& gradient);
}
#endif
