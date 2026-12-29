#pragma once

/// @file
/// @brief 再生中にスクリプトが変えた CVar を、停止したときに元へ戻す

namespace CoreEngine
{
    class ICVar;
}

namespace CoreEngine::Script::CVarWrites
{
    /// @brief スクリプトが cvar を変える直前に呼び、再生前の値を控える（同じ再生の 2 回目からは何もしない）
    /// @details エディタで再生している間だけ控える。書き出したゲームと、停止中のエディタ拡張では何もしない
    void RememberOriginal(ICVar& cvar);

    /// @brief 控えた全部を再生前の値へ戻す
    void RestoreAll();
}
