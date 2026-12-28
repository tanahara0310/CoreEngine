#pragma once

class asIScriptEngine;

namespace CoreEngine
{
    class EngineSystem;
}

namespace CoreEngine::Script
{
    /// @brief 雨の強さと濡れ具合を操作する関数をスクリプトへ登録する
    /// @details 名前空間 `Rain` の `SetAmount`・`SetWetness`・`GetAmount`・`GetWetness` を出す。
    /// @return すべて登録できたら true
    bool RegisterRainBinding(asIScriptEngine* engine, EngineSystem* engineSystem);
}
