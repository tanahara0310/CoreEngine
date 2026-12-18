#pragma once

#ifdef CORE_EDITOR

#include <imgui.h>

#include <array>

namespace CoreEngine
{
    class Camera;
    class OrbitFlyController;
}

namespace CoreEngine::Editor
{
    /// @brief シーンビューの右上に出す軸の印。軸の先を押すと、その軸の側から見る向きへカメラを回す
    /// @details 注視点と距離はそのままで、向きだけを変える。今の向きと合っている軸の先を押すと、反対の側から見る。
    class SceneViewAxisGizmo
    {
    public:
        /// @brief 軸の先を押せるように置き、押されたらカメラの向きを合わせる
        /// @param viewportPos シーンビューの画像の左上（ImGui の画面座標）
        /// @param viewportSize シーンビューの画像の大きさ
        /// @param camera 映しているカメラ
        /// @param orbit 向きを合わせるカメラの操作（nullptr なら軸の印を出さない）
        /// @return カーソルが軸の先にあれば true
        /// @note 物の選択より先に呼ぶ。描くのは `Draw`。
        bool Update(const ImVec2& viewportPos, const ImVec2& viewportSize, const Camera& camera,
                    OrbitFlyController* orbit);

        /// @brief `Update` で置いた軸の印を描く
        /// @note 選んだ物のギズモより後に呼ぶ。
        void Draw() const;

    private:
        /// @brief 画面に映した軸の先 1 つ
        struct AxisEnd
        {
            int direction = 0;   ///< 向きの番号（+X・−X・+Y・−Y・+Z・−Z の順）
            ImVec2 position{};   ///< 画面の位置
            float depth = 0.0f;  ///< 奥行き（大きいほど奥）
        };

        std::array<AxisEnd, 6> ends_{};  ///< 奥から順
        ImVec2 center_{};                ///< 印の中心
        float length_ = 0.0f;           ///< 中心から軸の先までの長さ
        float endRadius_ = 0.0f;        ///< 軸の先の丸の半径
        int hovered_ = -1;               ///< カーソルのある軸の先（ends_ の添字。無ければ -1）
        int aligned_ = -1;               ///< 今の向きと合っている向きの番号（合っていなければ -1）
        bool backgroundHovered_ = false; ///< カーソルが印の円の中にあるか
        bool visible_ = false;           ///< 印を出すか
    };
}

#endif // CORE_EDITOR
