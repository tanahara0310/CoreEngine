#pragma once

#ifdef CORE_EDITOR

#include "Graphics/Asset/AssetType.h"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

/// @file
/// @brief インスペクタの見た目の部品（セクションの見出し・ラベルが左の行・参照の欄）

namespace CoreEngine::InspectorLayout
{
    /// @brief セクションの出自（見出しの丸の色）
    enum class Origin
    {
        Native, ///< C++ の型（青）
        Script, ///< スクリプトのクラス（紫）
    };

    /// @brief セクションの見出しに並べるもの
    struct SectionHeader
    {
        const char* name = "";          ///< 見出しの文字
        Origin origin = Origin::Native; ///< 丸の色
        bool* enabled = nullptr;        ///< 有効のチェック（nullptr なら出さない）
        const char* tag = nullptr;      ///< 右端の札（nullptr なら出さない）
        const char* menuId = nullptr;   ///< ⋮ と右クリックで開くポップアップの ID（nullptr なら出さない）
    };

    /// @brief セクションの見出しを描く（押すと開閉する）
    /// @param enabledChanged 有効のチェックを切り替えたら true にする
    /// @return 開いていれば true
    /// @note 開閉の状態は今の ID スタックで覚える。呼ぶ側でセクションごとに PushID する。
    ///       `menuId` のポップアップは、呼ぶ側が同じ ID スタックで BeginPopup する。
    bool DrawSectionHeader(const SectionHeader& header, bool& enabledChanged);

    /// @brief 左の列にラベルを描き、次の欄を右の列の幅いっぱいに置く
    /// @param color ラベルの色
    /// @param popupId ラベルを右クリックしたときに開くポップアップの ID（nullptr なら開かない）
    /// @return ラベルにカーソルが乗っていれば true
    bool BeginRow(const char* label, const ImVec4& color, const char* popupId = nullptr);

    /// @brief 参照の欄の中身（種類の記号・名前・ID の頭）を枠の中へ描く
    /// @param drawList 描く先（コンボを開くとポップアップが今の窓になるので、開く前に控えたものを渡す）
    /// @param min 枠の左上
    /// @param max 中身を描いてよい範囲の右下（コンボの矢印を除く）
    /// @param icon 先頭の記号（nullptr なら出さない）
    /// @param name 名前
    /// @param idText 右端に淡く出す ID（nullptr か空なら出さない）
    /// @param error 見つからないなどの異常を赤で出すか
    void DrawReferencePreview(ImDrawList* drawList, const ImVec2& min, const ImVec2& max,
        const char* icon, const char* name, const char* idText, bool error);

    /// @brief 編集できない参照の欄（枠と中身）を描く
    /// @return 欄にカーソルが乗っていれば true
    bool ReferenceField(const char* icon, const char* name, const char* idText);

    /// @brief ID を頭の数文字に縮める（`aa660ef2…`）
    std::string ShortId(const std::string& id, std::size_t length = 8);

    /// @brief アセットの種類を表す記号（アセットブラウザと同じもの）
    const char* AssetGlyph(AssetType type);

    /// @brief 幅 width の項目を、今の行の右端へ寄せる
    void AlignToRight(float width);

    /// @brief 範囲の決まった数値の欄を、値の位置まで塗った下地の上に描く
    /// @param fraction 範囲の中での値の位置（0〜1 の外は端に丸める）
    /// @param drawField 欄を描いて、値が変わったら true を返す関数
    bool FilledField(float fraction, const std::function<bool()>& drawField);

    /// @brief ベクトルの欄（成分ごとの欄の左端に、軸の色の印と文字を添えて並べる）
    /// @param min 下限（min >= max なら制限しない）
    /// @param labels 成分の文字（nullptr なら X・Y・Z・W）
    /// @param format 成分の数の書式
    bool VectorField(const char* id, float* values, int count, float speed, float min, float max,
        const char* const* labels = nullptr, const char* format = "%.3f");

    /// @brief 色の欄（幅いっぱいのスウォッチを押すとピッカーが開く）
    /// @param hasAlpha false なら不透明度を出さない（`rgba` の 4 つ目は読み書きしない）
    /// @note ピッカーを同じグループの中で描くので、ピッカーを掴んだ・離したが呼ぶ側の直前の項目として見える。
    bool ColorSwatch(const char* id, float* rgba, bool hasAlpha);

    /// @brief 整数を名前の一覧から選ぶ欄
    /// @return 別の値を選んだら true
    bool EnumCombo(const char* id, int* value, const char* const* names, int count);

    /// @brief 番号の列挙を名前の配列から選ぶ欄（名前の並びは列挙の番号の順）
    /// @return 別の値を選んだら true
    template <class E, std::size_t N>
    bool EnumCombo(const char* id, E& value, const char* const (&names)[N])
    {
        int index = static_cast<int>(value);
        if (!EnumCombo(id, &index, names, static_cast<int>(N))) {
            return false;
        }
        value = static_cast<E>(index);
        return true;
    }

    /// @brief 注意書きの種類（左の帯と下地の色）
    enum class Message
    {
        Info,
        Warning,
        Error,
    };

    /// @brief 左に色の帯を付けた注意書きを、幅いっぱいに折り返して描く
    void HelpBox(const char* message, Message kind = Message::Info);

    /// @brief 淡い補足の文を、欄の幅で折り返して描く
    void Hint(const char* text);

    /// @brief 編集できない値の行（左にラベル、右に printf の書式で淡い文字）
    void InfoRow(const char* label, const char* format, ...) IM_FMTARGS(2);

    /// @brief コンポーネントの中のグループを開閉する見出し（矢印と文字。下地は塗らない）
    /// @return 開いていれば true（TreePop は要らない）
    bool Foldout(const char* label, bool defaultOpen = true);

    /// @brief 左にラベル（乗せると tooltip を出す）、右に欄を置く行を始める
    void LabelRow(const char* label, const char* tooltip = nullptr);

    /// @brief ラベルと DragFloat の行（範囲の外へは動かさない）
    /// @return 値を変えたら true
    bool DragFloatRow(const char* label, float& value, float speed, float min, float max, const char* format,
                      const char* tooltip = nullptr);

    /// @brief ラベルと DragInt の行（範囲の外へは動かさない）
    /// @return 値を変えたら true
    bool DragIntRow(const char* label, int32_t& value, float speed, int32_t min, int32_t max, const char* tooltip = nullptr);

    /// @brief 選べる値 1 つ（保存する値と、欄に出す名前）
    struct Choice
    {
        const char* value;
        const char* label;
    };

    /// @brief 値を選ぶ欄（幅いっぱい。今の値に合う物が無ければ先頭の名前を出す）
    /// @return 選び直したら true
    bool ChoiceCombo(const char* id, std::span<const Choice> choices, std::string& value);

    /// @brief 使うかのチェックと下限・上限の行に、使うときだけ「ぼかし」の行を続ける
    /// @return 値を変えたら true
    bool RangeRows(const char* label, bool& enabled, float& rangeMin, float& rangeMax, float& feather, float speed,
                   float min, float max, const char* format, const char* tooltip = nullptr);
}

#endif // CORE_EDITOR
