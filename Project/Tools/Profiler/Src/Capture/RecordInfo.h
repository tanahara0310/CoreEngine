#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tracy
{
    class Worker;
}

/// @file RecordInfo.h
/// @brief 記録の情報（エンジンが送ったアプリの情報と、読み込んだシーンの名前）を読む

namespace CoreEngine::Profiler
{
    class EventTrack;
    class FrameSnapshot;

    /// @brief 記録の情報。エンジンが送らなかった項目は空
    struct RecordInfo
    {
        std::string program;       ///< 相手の exe の名前
        std::string engine;        ///< 「CoreEngine v0.131.0（Development）」の行
        std::string version;       ///< エンジンの版（0.131.0）
        std::string configuration; ///< 構成（Development・Debug）
        bool debugBuild = false;   ///< Debug 版の記録（数字は Development より大きく出る）
        std::string project;
        std::string gpu;
        std::string screen;        ///< 画面の大きさとコマの枠の数
        std::string scene;         ///< 読み込んだシーン（いくつも読んだら「→」でつなぐ）
        std::vector<std::string> others; ///< ほかのアプリの情報の行
        uint64_t captureTime = 0;  ///< 記録を始めた時刻（1970 年からの秒）
        uint64_t frameCount = 0;
        int64_t span = 0;          ///< 記録の長さ（ナノ秒）

        /// @brief アプリの情報が 1 行も無い（古い記録）
        bool IsEmpty() const { return engine.empty() && project.empty() && gpu.empty() && screen.empty() && others.empty(); }
    };

    /// @brief 鍵をかけた受け取り役と、写した出来事から記録の情報を読む
    RecordInfo ReadRecordInfo(const tracy::Worker& worker, const EventTrack& events, const FrameSnapshot& frames);

    /// @brief 記録を始めた時刻の文字（2026-12-04 15:30）。分からなければ空
    std::string CaptureTimeText(uint64_t captureTime);

    /// @brief 記録の情報を「版・構成・プロジェクト・シーン・画面・GPU」の順の行にする（空の項目は出さない）
    std::vector<std::string> RecordInfoLines(const RecordInfo& info);

    /// @brief 2 つの記録で条件が違う所（構成・画面・シーン・GPU・プロジェクト）の文。どちらかが分からない項目は比べない
    std::vector<std::string> ConditionDifferences(const RecordInfo& before, const RecordInfo& after);
}
