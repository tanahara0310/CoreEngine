#pragma once

class asIScriptEngine;

namespace CoreEngine
{
    class EngineSystem;
}

namespace CoreEngine::Script
{
    /// @brief ゲームの途中でデカールを貼る関数をスクリプトへ登録する
    /// @details 名前空間 `Decals` の `Spawn`・`SpawnAttached`・`Remove`・`Clear`・`GetCount` を出す。
    ///          値型 `Vector3` と型 `GameObject` を先に登録しておくこと。
    /// @return すべて登録できたら true
    bool RegisterDecalBinding(asIScriptEngine* engine, EngineSystem* engineSystem);
}
