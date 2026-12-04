#pragma once

#include <Windows.h>

#include <optional>
#include <string>

/// @file FileDialog.h
/// @brief Windows のファイルを選ぶ窓（.tracy を開く・保存する・集計の Markdown を保存する）

namespace CoreEngine::Profiler::Platform
{
    /// @brief .tracy を選んで開く窓を出す
    /// @param title 窓の題
    /// @return 選んだファイルのパス。やめたら空
    std::optional<std::wstring> ShowOpenTraceDialog(HWND owner, const wchar_t* title = L"記録を開く");

    /// @brief .tracy の保存先を選ぶ窓を出す（同じ名前があれば上書きを確かめる）
    /// @param defaultName 最初に入っているファイル名
    /// @return 選んだファイルのパス。やめたら空
    std::optional<std::wstring> ShowSaveTraceDialog(HWND owner, const std::wstring& defaultName);

    /// @brief 集計の Markdown（.md）の保存先を選ぶ窓を出す（同じ名前があれば上書きを確かめる）
    /// @param defaultName 最初に入っているファイル名
    /// @param title 窓の題
    /// @return 選んだファイルのパス。やめたら空
    std::optional<std::wstring> ShowSaveReportDialog(HWND owner, const std::wstring& defaultName, const wchar_t* title);
}
