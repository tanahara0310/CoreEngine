#pragma once

#include "Editor/ImGui/ImGuiAll.h"
#include <ImGuizmo.h>
#include "Math/Matrix/Matrix4x4.h"
#include "UI/UIElement.h"

namespace CoreEngine
{
    class GameObject;
    class Camera;

    /// @brief UI 要素を置いている親の座標（ギズモが親の中で動かすのに使う）
    struct UIGizmoFrame
    {
        bool      hasParent = false;                   ///< 親があるか（無ければ親の座標 = キャンバス座標）
        Matrix4x4 parentToCanvas{};                    ///< 親の座標 → キャンバス座標（親があるときだけ使う）
        Vector2   anchorBase = { 0.0f, 0.0f };         ///< 位置が 0 のときの基準点（親の座標）
        Vector2   sizeBase = { 0.0f, 0.0f };           ///< 大きさが 0 のときの実際の大きさ（伸ばしている向きだけ 0 でない）
    };

    /// @brief ImGuizmo操作クラス
    class Gizmo {
    public:
        /// @brief ギズモの操作モード
        enum class Mode {
            Translate,  // 移動
            Rotate,     // 回転
            Scale       // スケール
        };

        /// @brief 移動と回転のギズモをワールドの軸に合わせるか（CVar d.Gizmo.WorldSpace）
        /// @return true ならワールドの X・Y・Z、false ならオブジェクトの向き（拡縮はどちらでもオブジェクトの向き）
        static bool IsWorldSpace();

        /// @brief 移動と回転のギズモの向きを変える（Undo には積まない）
        static void SetWorldSpace(bool worldSpace);

        /// @brief フレーム開始時の準備
        /// @param viewportPos ビューポートの位置
        /// @param viewportSize ビューポートのサイズ
        static void Prepare(const ImVec2& viewportPos, const ImVec2& viewportSize);

        /// @brief ギズモを描画し、オブジェクトのトランスフォームを操作（3D用）
        /// @param object 操作対象のオブジェクト
        /// @param camera カメラ
        /// @param mode 操作モード
        /// @return トランスフォームが変更された場合true
        static bool Manipulate(GameObject* object, const Camera* camera, Mode mode = Mode::Translate);

        /// @brief UI 要素用ギズモを描画し、レイアウトを操作する
        /// @param layout 操作対象のレイアウト。変更はこの引数へ直接書き戻す
        /// @param referenceSize UI の基準解像度（UIRenderer::GetScreenSize）
        /// @param mode 操作モード
        /// @param frame 親の座標
        /// @return 変更された場合 true
        /// @details
        ///  UI はカメラに依存しないので、ビューを単位行列、
        ///  射影を「基準解像度 → NDC」の正射影として渡す。
        ///  これは UIRenderer が実際の描画で使うのと同じ変換なので、
        ///  ギズモは画面に出ている UI とぴったり重なる。
        ///
        ///  スケールは `UILayout::size` に対応させてある。
        ///  スプライトの scale と同じ感覚で矩形を伸ばせるようにするため。
        static bool ManipulateUI(UILayout& layout, const Vector2& referenceSize,
            Mode mode, const UIGizmoFrame& frame);

        /// @brief ワールド座標 1 点を移動ギズモで操作する
        /// @param position 操作対象。変更はここへ直接書き戻す
        /// @param camera 視点カメラ
        /// @return 動かされたら true
        /// @details GameObject を持たない編集対象（カメラのキーフレーム位置、注視点など）を
        ///          ビューポート上で直接掴めるようにするためのもの。
        static bool ManipulatePoint(Vector3& position, const Camera* camera);

        /// @brief ギズモが現在操作中かどうか
        /// @return 操作中ならtrue
        static bool IsUsing();

        /// @brief ギズモがホバー中かどうか
        /// @details このクラスの Manipulate〜 で描いたギズモについて、直前の Manipulate〜 の時点の状態を返す
        ///          （スクリプトのハンドルなど、後から別の ID で描いたものには左右されない）。
        /// @return ホバー中ならtrue
        static bool IsOver();

    private:
        /// @brief 今描いたギズモのホバーを覚える
        static void RememberOver();

        static ImVec2 viewportPos_;
        static ImVec2 viewportSize_;
        static bool over_;
        static int overFrame_;
    };
}
