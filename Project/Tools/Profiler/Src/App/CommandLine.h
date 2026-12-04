#pragma once

#include <string>
#include <vector>

/// @file CommandLine.h
/// @brief 窓を作らずに記録・集計・比べるコマンド（--report・--capture・--compare）

namespace CoreEngine::Profiler::CommandLine
{
    /// @brief 引数にコマンド（--report・--capture・--compare）があるか
    bool IsCommand(const std::vector<std::wstring>& arguments);

    /// @brief コマンドを走らせる。文字は呼んだ端末か、向け先のファイルへ出す
    /// @return 終わりの番号（0 成功・1 引数の誤り・2 記録を開けない・つなげない・3 書けない・4 つながる前にやめた）
    int Run(const std::vector<std::wstring>& arguments);
}
