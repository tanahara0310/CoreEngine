#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace CoreEngine
{
    /// @brief 元のファイル（PNG など）から作るデータ（派生データ）の置き場と、作り直しの判定
    /// @details 探す順はクック済み（Cooked/）→ 開発中の置き場（Intermediate/DerivedData/）→ いま変換。
    ///          開発中の置き場の派生データは、隣の .ddinfo に控えた「元のファイルの大きさと日時・派生キー」と比べて使う。
    ///          派生キーは元のファイルの中身・種類・変換の設定と版の SHA-256。大きさか日時が違うときだけ中身を読み直す。
    ///          開発中の置き場の派生データは zstd で圧縮して置く。書き出したゲームは変換しない（無ければ Missing）。
    namespace DerivedData
    {
        /// @brief 派生データをどこから得たか
        enum class Origin
        {
            Cooked,       ///< 書き出し時に作った物
            Intermediate, ///< 開発中に作ってあった物
            Imported,     ///< いま元のファイルから作った物
            Missing,      ///< 得られなかった
        };

        /// @brief 派生データ 1 つの頼み
        struct Request
        {
            std::string kind;                     ///< 種類（"Texture" など。キー・置き場・件数に使う）
            std::filesystem::path source;         ///< 元のファイル（絶対パス）
            std::filesystem::path cooked;         ///< クック済みの置き場（絶対パス。無ければ空）
            std::filesystem::path cookedFallback; ///< cooked が無いときに代わりに使うクック済みの置き場（使うと警告を出す）
            std::filesystem::path intermediate;   ///< 開発中の置き場（絶対パス）
            std::string settings;                 ///< 変換の設定（キーに入る）
            uint32_t importerVersion = 1;         ///< 変換の版（キーに入る）
        };

        /// @brief 元のファイルを output へ変換する（書けたら true）
        using Importer = std::function<bool(const std::filesystem::path& source, const std::filesystem::path& output)>;

        /// @brief 探した結果
        struct Result
        {
            std::filesystem::path path;      ///< 読む派生データ（Missing なら空）
            Origin origin = Origin::Missing;
            std::string key;                 ///< 派生キー（クック済みを使ったときは空）
        };

        /// @brief クック済み → 開発中の置き場 → （書き出したゲームでなければ）いま変換、の順に探す
        /// @note ワーカースレッドから呼んでよい。同じ置き場への変換は 1 スレッドずつ行う。
        Result Find(const Request& request, const Importer& importer);

        /// @brief 開発中の置き場の派生データを新しくして返す（書き出しのクックが使う）
        Result EnsureIntermediate(const Request& request, const Importer& importer);

        /// @brief 派生データを読む関数（読めたら true）
        using Reader = std::function<bool(const std::filesystem::path& derived)>;

        /// @brief 既にある派生データを reader で読む（無ければ変換せずに false）
        /// @param allowStale 開発中の置き場の物が元のファイルや設定に合わなくても読む
        /// @details クック済みがあればそれを読む。開発中の置き場の物は、変換と重ならないよう置き場の権利を持ったまま読む
        bool ReadExisting(const Request& request, bool allowStale, const Reader& reader);

        /// @brief 開発中の置き場にある派生データ 1 つ
        struct IntermediateEntry
        {
            std::filesystem::path path;   ///< 派生データの絶対パス
            std::filesystem::path source; ///< 元のファイルの絶対パス（.ddinfo を読めなければ空）
        };

        /// @brief 消した・圧縮した数と大きさ
        struct CleanupStats
        {
            uint32_t files = 0; ///< 消した・圧縮したファイルの数
            uint64_t bytes = 0; ///< 消した大きさ・圧縮で減った大きさ（バイト）
        };

        /// @brief kind の置き場から、keep が残すと言わない派生データ（と .ddinfo）を消す
        /// @param startedAt これより後に書いた物は消さない
        /// @details この起動で Find・EnsureIntermediate が返した物は消さない。変換の途中で残った一時ファイルと、
        ///          片方しか無い派生データと .ddinfo も消す（startedAt より前に書いた物だけ）
        CleanupStats RemoveUnused(std::string_view kind, const std::function<bool(const IntermediateEntry&)>& keep,
            std::filesystem::file_time_type startedAt, std::stop_token stop);

        /// @brief kind の置き場の、圧縮していない派生データを zstd で圧縮し直す（変換はやり直さない）
        CleanupStats CompressUncompressed(std::string_view kind, std::stop_token stop);

        /// @brief 開発中の置き場のフォルダ（<プロジェクト>/Intermediate/DerivedData/<kind>）
        std::filesystem::path IntermediateDirectory(std::string_view kind);

        /// @brief 開発中の置き場（IntermediateDirectory(kind)/<GUID><extension>。GUID が無ければ綴りのハッシュを名前にする）
        std::filesystem::path IntermediatePath(std::string_view kind, const std::filesystem::path& source,
            std::string_view extension);

        /// @brief Find が返した件数を、種類ごとに Origin 別で 1 行ずつ出す
        void LogSummary();
    }
}
