#pragma once

class asIScriptEngine;

namespace CoreEngine::Script
{
    /// @brief 超解像の方式と画質を操作する関数をスクリプトへ登録する
    /// @details 名前空間 `Upscaling` の `SetMethod`・`GetMethod`・`GetActiveMethod`・`IsAvailable`・`SetQuality`・
    ///          `GetQuality`・`SetSharpness`・`GetSharpness`・`ResetHistory` と、
    ///          列挙 `UpscaleMethod`・`UpscaleQuality` を出す。
    /// @return すべて登録できたら true
    bool RegisterUpscalingBinding(asIScriptEngine* engine);
}
