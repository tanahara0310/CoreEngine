#pragma once

#ifdef CORE_EDITOR

#include "VfxPreview.h"

#include "GameObject/ObjectId.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace CoreEngine
{
    class EngineSystem;
    class GameObjectManager;
    class IComponent;
    class VisualEffectComponent;
    struct ParticleDrawSettings;
    struct VisualEffectEmitterDesc;
}

namespace CoreEngine::Editor
{
    struct VfxEditorDocument;

    /// @brief VFX エディタの窓（開いたエフェクトをタブで並べる）
    /// @details 左に放出元の一覧、中に放出元ごとの時間軸、右に選んだ放出元の描き方とモジュールを出す。
    ///          開いている間は、シーンにプレビューを出して窓の経過時間で進める（停止中も）。
    ///          Hierarchy で VisualEffect を付けた物を選んでいる間は、停止中もその部品を再生して見せる。
    class VfxEditor
    {
    public:
        /// @brief 窓の名前（パネルの id）
        static constexpr const char* kPanelId = "VFX Editor";

        /// @brief Project の窓からエフェクトをドラッグするときの名前（中身はファイル名）
        static constexpr const char* kEffectPayload = "VFX_FILE";

        static VfxEditor& Get();

        void Initialize(EngineSystem* engine);
        void Finalize();

        /// @brief 窓の中身を描く
        void Draw();

        /// @brief 毎フレーム呼ぶ（窓を閉じたらプレビューを消し、選んでいる部品を停止中に進める）
        void Tick();

        /// @brief エフェクトを開く（開いていればそのタブへ切り替える）
        /// @return 読めたら true
        bool Open(const std::filesystem::path& file);

        /// @brief 保存していない変更のあるエフェクトがあるか
        bool HasUnsavedChanges() const;

        /// @brief 開いているエフェクトの中身を、控えた JSON の文へ戻す（Undo / Redo から呼ぶ）
        void RestoreDocument(const void* document, const std::string& text);

        /// @brief 放出元を 1 本持つエフェクトのファイルを作る
        /// @param folder 置くフォルダ（絶対パスか `Application/…` の綴り）
        /// @param name 拡張子を除いた名前
        /// @return 作れたら true（作れなければ error に訳を書く）
        static bool CreateEffectFile(const std::filesystem::path& folder, const std::string& name,
            std::filesystem::path* created, std::string* error);

        /// @brief パーティクルの部品の今の設定を、放出元 1 本のエフェクトとして書き出して開く
        /// @return 書けたら true
        bool ExportParticle(IComponent& particle);

        /// @brief VisualEffect のインスペクタの後ろに足す欄
        void DrawComponentExtra(VisualEffectComponent& effect);

        /// @brief パーティクルの部品のインスペクタの、モジュールの欄の前に足すボタン
        void DrawParticleExtra(IComponent& particle);

    private:
        VfxEditor();
        ~VfxEditor();
        VfxEditor(const VfxEditor&) = delete;
        VfxEditor& operator=(const VfxEditor&) = delete;

        VfxEditorDocument* FindDocument(const void* document);

        void DrawDocument(VfxEditorDocument& document);
        void DrawToolbar(VfxEditorDocument& document);
        void DrawEmitterList(VfxEditorDocument& document);
        void DrawTimeline(VfxEditorDocument& document);
        void DrawEmitterInspector(VfxEditorDocument& document);
        /// @brief 選んでいる時間軸の出来事（音・揺れ・光）の欄
        void DrawTrackInspector(VfxEditorDocument& document);
        void DrawCloseDialog();
        void CloseDocument(size_t index);

        /// @brief 保存し、同じエフェクトを指すシーンの部品を読み直す
        void Save(VfxEditorDocument& document);

        /// @brief 同じエフェクトを指すシーンの部品を読み直す
        void ReloadSceneEffects(const VfxEditorDocument& document);

        /// @brief Hierarchy で選んでいる VisualEffect を停止中に進める
        void TickSelectionPreview(float deltaTime);

        /// @brief 変えたところがあれば、操作を終えたときに Undo の履歴へ積む
        void CommitIfChanged(VfxEditorDocument& document);

        /// @brief 板ポリの粒の「光を受ける」の欄
        void DrawReceiveLightSetting(VfxEditorDocument& document, ParticleDrawSettings& draw);
        /// @brief 板ポリの粒の描き方の欄（ビルボード・連番の絵・柔らかさ・光を受けるか・並べ替え）
        void DrawBillboardSettings(VfxEditorDocument& document, VisualEffectEmitterDesc& desc);
        /// @brief 板ポリの粒の材質と、材質が読む 2 つの値
        void DrawMaterialSettings(VfxEditorDocument& document, VisualEffectEmitterDesc& desc);

        /// @brief 出来事の欄（出来事でだけ出す・消えたとき／床に当たったときに出す放出元）
        void DrawEventSettings(VfxEditorDocument& document, VisualEffectEmitterDesc& desc);

        EngineSystem* engine_ = nullptr;
        std::vector<std::unique_ptr<VfxEditorDocument>> documents_;
        size_t activeDocument_ = 0;
        std::optional<size_t> closingDocument_;
        bool focusRequested_ = false;
        int drawnFrame_ = -1;  ///< 窓を描いた ImGui のフレーム

        VfxPreview preview_;

        // 選んでいる部品のプレビュー（停止中）
        GameObjectManager* selectionObjects_ = nullptr;
        ObjectId selectionTarget_{};
        float selectionFinishedTime_ = 0.0f;
    };
}

#endif // CORE_EDITOR
