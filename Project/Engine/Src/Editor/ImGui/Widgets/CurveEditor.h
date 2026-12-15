#pragma once
#ifdef CORE_EDITOR
#include "Math/Vector/Vector2.h"
#include <imgui.h>
#include <vector>

namespace CoreEngine::UI::Widgets
{
    /// @brief 曲線の欄の決まりごと
    struct CurveEditorSpec {
        Vector2 rangeMin = { 0.0f, 0.0f };  ///< 描いて編集する範囲の左下
        Vector2 rangeMax = { 1.0f, 1.0f };  ///< 描いて編集する範囲の右上
        ImVec2 size = { 0.0f, 0.0f };       ///< 大きさ（0 の向きは、幅は欄の幅・高さは 80）
    };

    /// @brief 点を通るなめらかな曲線（KeyCurve）を描いて編集する欄
    /// @details 点を左ドラッグで動かし、何も無い所のダブルクリックで足し、右クリックで消す（最後の 1 点は消さない）。
    ///          second を渡すと 2 本目も同じ枠で描いて編集し、2 本の間を塗る。点を足す線は、マウスに近い方
    /// @param keys 1 本目の点（変わったら x の順に並べ直す）
    /// @param second 2 本目の点（nullptr なら 1 本）
    /// @return 点が変わったら true
    bool CurveEditor(const char* id, std::vector<Vector2>& keys, std::vector<Vector2>* second, const CurveEditorSpec& spec);

    /// @brief 曲線を枠の中に描くだけ（点は出さず、操作も受けない）
    /// @param second 2 本目の点（nullptr なら 1 本）。2 本の間を塗る
    void DrawCurve(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
        const std::vector<Vector2>& keys, const std::vector<Vector2>* second,
        const Vector2& rangeMin, const Vector2& rangeMax);
}
#endif
