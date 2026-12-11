#pragma once

namespace CoreEngine
{
    struct RenderContext;

    /// @brief G バッファの段で、モデルを描いた後に深度と 4 枚へ書き足す描き手
    class IGBufferDrawer {
    public:
        virtual ~IGBufferDrawer() = default;

        /// @brief 深度と 4 枚を描画先に束ねた状態で呼ぶ（クリアはしない）
        /// @param context このフレームの描画の文脈（viewSettings.viewType が描くビュー）
        virtual void DrawGBuffer(const RenderContext& context) = 0;
    };

    /// @brief G バッファの描き手の登録先（登録した順に呼ぶ）
    namespace GBufferDrawers
    {
        /// @brief 描き手を足す（同じものを 2 回足しても 1 回だけ呼ぶ）
        void Add(IGBufferDrawer* drawer);

        /// @brief 描き手を外す
        void Remove(IGBufferDrawer* drawer);

        /// @brief 登録した描き手があるか
        bool HasAny();

        /// @brief 登録した描き手を順に呼ぶ
        void DrawAll(const RenderContext& context);
    }
}
