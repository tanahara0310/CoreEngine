#pragma once

#ifdef CORE_EDITOR

#include "Particle/Vfx/VisualEffectDocument.h"

#include <filesystem>
#include <memory>
#include <string>

namespace CoreEngine
{
    class EmitterBase;
}

namespace CoreEngine::Editor
{
    /// @brief プレビューを出す場所
    enum class VfxPreviewPlace
    {
        CameraFront, ///< シーンのカメラの前 5m
        Selected,    ///< Hierarchy で選んでいる物の位置
        Origin,      ///< 原点
    };

    /// @brief 時間軸でドラッグしている所
    enum class VfxTimelineDrag
    {
        None,
        Body,  ///< 帯（開始をずらす）
        End,   ///< 帯の右端（放出元の長さを変える）
        Track, ///< 時間軸の出来事の印（時刻をずらす）
    };

    /// @brief VFX エディタで開いているエフェクト 1 つ（中身・選んでいる放出元・プレビューの設定）
    /// @details 編集は data を書き換え、MarkChanged で操作の名前を残す。Undo の履歴へ積むのは窓が行う。
    struct VfxEditorDocument
    {
        /// @brief ファイルから読む（読めなければ nullptr）
        static std::unique_ptr<VfxEditorDocument> Load(const std::filesystem::path& sourceFile);

        /// @brief エフェクトを保存の形の文にする
        static std::string ToText(const VisualEffectDocument& effect);

        /// @brief 一時ファイルへ書いてから差し替える
        /// @return 書けたら true
        static bool WriteText(const std::filesystem::path& target, const std::string& text);

        /// @brief `Application/Assets/…` の綴り（区切りは `/`）
        static std::string ToAssetPath(const std::filesystem::path& fullPath);

        /// @brief 放出元の今のモジュールの値（描き方の欄は除く）
        static json CaptureModules(const EmitterBase& emitter);

        /// @brief 放出元を 1 本持つ空のエフェクト
        static VisualEffectDocument MakeEmpty();

        /// @brief 既定の値の放出元（エンジンの柔らかい丸の画像を貼る）
        /// @param cycle 1 周の長さ（主モジュールの持続時間）
        static VisualEffectEmitterDesc MakeDefaultEmitter(const std::string& name, ParticleBackend backend, float cycle);

        /// @brief 保存していない変更があるか
        bool IsDirty() const { return currentText != savedText; }

        /// @brief 控えた JSON の文へ戻す（Undo / Redo）
        /// @return 読めたら true
        bool Restore(const std::string& text);

        /// @brief ファイルへ書く
        /// @return 書けたら true
        bool Save();

        /// @brief 変えたことを残す（次に履歴へ積むときの操作の名前。最初の 1 つを使う）
        void MarkChanged(const char* label);

        /// @brief 選んでいる放出元（無ければ nullptr）
        VisualEffectEmitterDesc* SelectedEmitter();

        /// @brief 選んでいる時間軸の出来事（無ければ nullptr）
        VisualEffectTrackEvent* SelectedTrackEvent();

        /// @brief 放出元の名前を、ほかと重ならない名前にする
        std::string UniqueEmitterName(const std::string& base) const;

        std::filesystem::path file;
        std::string assetPath;  ///< `Application/Assets/…`
        std::string title;
        VisualEffectDocument data;

        std::string currentText;   ///< 最後に履歴へ積んだか保存したときの中身
        std::string savedText;     ///< 最後に保存（読み込み）したときの中身
        std::string committedText; ///< 最後に Undo の履歴へ積んだときの中身
        std::string pendingLabel;  ///< 次に履歴へ積む操作の名前（空なら変えていない）
        std::string notice;        ///< 窓の下に出す知らせ
        bool selectOnNextFrame = false;

        int selectedEmitter = 0;   ///< 選んでいる放出元の番号（-1 なら無し）
        int selectedTrack = -1;    ///< 選んでいる時間軸の出来事の番号（-1 なら無し）

        // プレビュー
        bool previewPaused = false;
        bool previewStopped = false;  ///< 止めるで粒を消した（再生で頭から流す）
        float previewSpeed = 1.0f;
        bool previewRepeat = true;  ///< 終わったら頭から流し直す
        VfxPreviewPlace place = VfxPreviewPlace::CameraFront;
        bool restartRequested = true;

        // 時間軸
        VfxTimelineDrag drag = VfxTimelineDrag::None;
        int dragEmitter = -1;
        int dragTrack = -1;
        float dragStartValue = 0.0f;  ///< ドラッグを始めたときの開始か長さ
        float dragMouseX = 0.0f;      ///< ドラッグを始めたときのマウスの位置
        float dragSpan = 0.0f;        ///< ドラッグを始めたときの時間軸の幅（秒）
        float trackAddTime = 0.0f;    ///< 右クリックで時間軸の出来事を足す時刻
    };
}

#endif // CORE_EDITOR
