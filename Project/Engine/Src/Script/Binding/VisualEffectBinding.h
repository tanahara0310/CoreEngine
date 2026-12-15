#pragma once

class asIScriptEngine;

namespace CoreEngine
{
    class EngineSystem;
}

namespace CoreEngine::Script
{
    /// @brief 一発のエフェクトの関数をスクリプトへ登録する
    /// @details 名前空間 `VisualEffects` の `Play`・`PlayAttached`・`ClearAll` を出す。
    ///          出したエフェクトはオブジェクトのハンドルで返す（`.visualEffect` で部品を引ける）。
    ///          値型 `Vector3` と型 `GameObject` を先に登録しておくこと。
    /// @return すべて登録できたら true
    bool RegisterVisualEffectBinding(asIScriptEngine* engine, EngineSystem* engineSystem);
}
