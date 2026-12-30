#pragma once

#ifdef CORE_EDITOR

namespace CoreEngine::Editor
{
    /// @brief エディタの起動後に、裏のスレッドでキャッシュを片付ける
    /// @details シェーダのキャッシュから、もう当たらないエントリを消す。
    ///          開発中の派生データ（テクスチャ・モデル）から、元のファイルが無い物・プロジェクトのどこからも指されない
    ///          アセットの物・実行時に読まない色空間の版を消し、残りのうち圧縮していない物を zstd で圧縮する。
    ///          指されるかは、Application/Assets のファイル（モデル・テクスチャ・音と .meta を除く）と Application/Config から
    ///          たどって決める。Engine/Assets と Resources フォルダ（AssetReferences::IsInResourcesFolder）の物と、
    ///          この起動で読んだ物と、片付けを始めた後に書いた物は消さない。
    ///          たどり着いたモデルの派生データが無いときは、そのモデルと同じフォルダ（とその下）の画像の物は残す。
    namespace CacheCleanup
    {
        /// @brief 片付けを裏のスレッドで始める
        /// @note スレッドの優先度は下げない。下げると、CPU が混んでいる間はファイルを開く呼び出しが
        ///       返らなくなり、`Stop` がそれを待つ。
        void Start();

        /// @brief 片付けを止め、スレッドが終わるまで待つ
        void Stop();
    }
}

#endif // CORE_EDITOR
