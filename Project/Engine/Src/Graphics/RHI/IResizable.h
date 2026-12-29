#pragma once

#include <cstdint>

namespace CoreEngine
{
    /// @brief 画面の大きさ・描く大きさの変化の通知を受け取るクラスが実装するインターフェース
    /// @details GraphicsCore::RegisterResizable() で登録すると、
    ///          メインスワップチェーンの再作成が完了した後、登録順に
    ///          GraphicsCore::OnWindowResize() から呼ばれる。描く大きさだけが変わったときは
    ///          GraphicsCore::SetRenderScale() から呼ばれる。描く大きさは GraphicsCore::GetRenderWidth() で読む。
    ///          登録した側は破棄時に必ず GraphicsCore::UnregisterResizable() で解除すること
    class IResizable {
    public:
        virtual ~IResizable() = default;

        /// @brief 大きさが変わったときの処理
        /// @param width クライアント領域（画面）の幅
        /// @param height クライアント領域（画面）の高さ
        virtual void OnWindowResize(int32_t width, int32_t height) = 0;
    };
}
