#pragma once

class asIScriptEngine;

namespace CoreEngine::Script
{
    /// @brief 試験の結果をログへ決まった形で出す関数をスクリプトの名前空間 `Test` へ登録する
    /// @details `Test::Check(bool, msg)` / `Pass(msg)` / `Fail(msg)` / `Done()`。
    ///          ログの分類 `Script/Test` に「PASS: 文」（情報）・「FAIL: 文」（エラー）・「DONE」（情報）を出す。
    /// @return すべて登録できたら true
    bool RegisterTestBinding(asIScriptEngine* engine);
}
