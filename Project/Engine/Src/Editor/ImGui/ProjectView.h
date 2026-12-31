#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <filesystem>
#include <unordered_map>
#include <d3d12.h>
#include <wrl.h>

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief Unityスタイルのプロジェクトビュー
    /// Assetsフォルダ以下の階層を表示し、ファイルとフォルダを管理する
    class ProjectView {
    public:
        /// @brief 初期化
        /// @param dxCommon DirectX共通クラスへのポインタ
        void Initialize(GraphicsCore* dxCommon);

        /// @brief 更新（ImGuiウィンドウの描画）
        void Update();

        /// @brief 終了処理
        void Finalize();

        /// @brief プロジェクトビューの表示状態を設定
        /// @param visible 表示するかどうか
        void SetVisible(bool visible) { isVisible_ = visible; }

        /// @brief プロジェクトビューの表示状態を取得
        /// @return 表示状態
        bool IsVisible() const { return isVisible_; }

        /// @brief 選択中のアセット（無ければ空）
        const std::filesystem::path& GetSelectedAsset() const { return selectedPath_; }

        /// @brief 項目をクリックして選び直した回数（変わったら、選んだアセットをインスペクタに出す）
        std::uint64_t GetSelectionClickCount() const { return selectionClickCount_; }

        /// @brief 開いているフォルダ（`Application/…` か `Engine/…` の綴り。仮想ルートなら空）
        std::filesystem::path GetCurrentFolder() const;

        /// @brief フォルダを開く（`Application/…` か `Engine/…` の綴り。アセットのフォルダの外や無いフォルダなら何もしない）
        void OpenFolder(const std::filesystem::path& relativeFolder);

        /// @brief 一覧表示にしているか（false ならグリッド表示）
        bool IsListView() const { return useListView_; }
        void SetListView(bool listView) { useListView_ = listView; }

        /// @brief 選択中のアセットの情報を Inspector へ描く
        /// @note 種類・GUID・パスと、そのアセットを参照しているファイルの一覧を出す。
        void DrawSelectedAssetInspector();

        /// @brief アセットの種類（表示と絞り込みに使う）
        enum class Kind {
            Any,        ///< 絞り込みで「すべて」を表す（エントリには付かない）
            Folder,
            Model,
            Texture,
            Prefab,
            Script,
            Scene,
            Audio,
            Material,
            Shader,
            ShaderGraph,
            Animator,
            VisualEffect,
            Decal,
            LightProfile,
            Data,
            Other,
        };

    private:
        /// @brief エントリ（ファイルまたはフォルダ）の情報
        struct Entry {
            std::string name;           // 名前
            std::filesystem::path path; // フルパス
            bool isDirectory;           // ディレクトリかどうか
            Kind kind = Kind::Other;    // 種類
        };

        /// @brief PNGプレビューの情報
        struct PNGPreviewInfo {
            D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle = {};
            float width = 0.0f;
            float height = 0.0f;
        };

        /// @brief 現在のディレクトリの内容を取得
        /// @return エントリのリスト
        std::vector<Entry> GetCurrentDirectoryContents();

        /// @brief ディレクトリの移動を頼む
        /// @param path 移動先のパス
        /// @note 実際に移るのはフレームの最後（描画の途中でキャッシュを捨てないため）。
        void NavigateToDirectory(const std::filesystem::path& path);

        /// @brief 頼まれていた移動を行う
        void ApplyPendingNavigation();

        /// @brief 親ディレクトリに戻る
        void NavigateUp();

        /// @brief グリッドレイアウトで項目を表示
        /// @param entries エントリのリスト
        void DrawGridLayout(const std::vector<Entry>& entries);

        /// @brief 一覧（名前・種類・GUID の表）で項目を表示
        void DrawListLayout(const std::vector<Entry>& entries);

        /// @brief 検索欄と種類の絞り込みを描画
        void DrawFilterBar();

        /// @brief そのアセットを参照しているファイルを探し直す
        void RebuildReferences(const std::filesystem::path& assetPath);

        /// @brief 絞り込みを通ったエントリだけを集める
        std::vector<Entry> FilterEntries(const std::vector<Entry>& entries) const;

        /// @brief 1 件分のクリック・ダブルクリック・ドラッグ開始を処理する
        /// @param index entries 内の位置
        void HandleEntryInteraction(const Entry& entry, int index);

        /// @brief アイコンを描画
        /// @param entry エントリ情報
        void DrawIcon(const Entry& entry);

        /// @brief PNGプレビューテクスチャを取得
        /// @param filePath PNGファイルのパス
        /// @return テクスチャのGPUハンドルとサイズ
        PNGPreviewInfo GetPNGPreview(const std::filesystem::path& filePath);

        /// @brief フォルダツリーを再帰的に描画
        /// @param path 描画するフォルダのパス
        /// @param depth ツリー深さ
        void DrawFolderTree(const std::filesystem::path& path, int depth = 0);

        /// @brief パンくずリスト（ブレッドクラム）を描画
        void DrawBreadcrumb();

        /// @brief 表示用のパスを取得
        /// @param fullPath フルパス
        /// @return 「Assets > Application > …」の形の綴り
        std::string GetRelativePath(const std::filesystem::path& fullPath);

        /// @brief ファイルを関連付けアプリで開く
        /// @param filePath 対象ファイルパス
        void OpenFile(const std::filesystem::path& filePath);

        /// @brief 一覧の空きを右クリックしたときのメニュー（作成）
        void DrawCreateContextMenu();

        /// @brief 新しいスクリプトを作る窓
        /// @note 置き先の既定は今開いているフォルダ。スクリプトのフォルダの外は断る。
        void DrawNewScriptDialog();

        /// @brief 新しいスクリプトを作る窓を開く（置き先を今のフォルダで埋める）
        void OpenNewScriptDialog();

        /// @brief 新しいマテリアル（.mat）を今のフォルダへ作る窓
        void DrawNewMaterialDialog();

        /// @brief 新しいマテリアルを作る窓を開く
        void OpenNewMaterialDialog();

        /// @brief 新しいシェーダーグラフを今のフォルダへ作る窓
        void DrawNewShaderGraphDialog();

        /// @brief 新しいシェーダーグラフを作る窓を開く
        /// @param subGraph サブグラフを作る
        void OpenNewShaderGraphDialog(bool subGraph);

        /// @brief 新しいアニメーター設定（.animator）を今のフォルダへ作る窓
        void DrawNewAnimatorDialog();

        /// @brief 新しいアニメーター設定を作る窓を開く
        void OpenNewAnimatorDialog();

        /// @brief 新しいエフェクト（.vfx）を今のフォルダへ作る窓
        void DrawNewEffectDialog();

        /// @brief 新しいデカール（.decal）を今のフォルダへ作る窓
        void DrawNewDecalDialog();

        /// @brief 新しいエフェクトを作る窓を開く
        void OpenNewEffectDialog();

        /// @brief 新しいデカールを作る窓を開く
        void OpenNewDecalDialog();

        /// @brief 項目 1 件の右クリックメニュー（コピー・切り取り・名前の変更・削除）
        void DrawEntryContextMenu(const Entry& entry);

        /// @brief 左のフォルダの木の右クリックメニュー（作成・名前の変更・削除）
        /// @param folder 右クリックしたフォルダ
        void DrawFolderContextMenu(const std::filesystem::path& folder);

        /// @brief 今のフォルダが無くなっていたら、残っている一番近い親へ移る
        void LeaveMissingFolder();

        /// @brief 名前を変えたフォルダの中にいたら、新しい名前の側へ付いていく
        void FollowRenamedFolder(const std::filesystem::path& before, const std::filesystem::path& after);

        /// @brief 選ばれているか
        bool IsSelected(const std::filesystem::path& path) const;

        /// @brief クリックに応じて選択を入れ替える（Ctrl で足し引き・Shift で範囲）
        void UpdateSelection(const Entry& entry, int index);

        /// @brief 操作の対象（複数選んでいればその全部。何も無ければ空）
        std::vector<std::filesystem::path> SelectedPaths() const;

        /// @brief 新しいフォルダを作る窓
        void DrawNewFolderDialog();

        /// @brief 新しいフォルダを作る窓を開く
        /// @param parent 作る場所
        void OpenNewFolderDialog(const std::filesystem::path& parent);

        /// @brief 名前を変える窓
        void DrawRenameDialog();

        /// @brief 削除の確認の窓
        void DrawDeleteDialog();

        /// @brief 名前を変える窓を開く
        void OpenRenameDialog(const std::filesystem::path& target);

        /// @brief 削除の確認の窓を開く
        void OpenDeleteDialog(std::vector<std::filesystem::path> targets);

        /// @brief 控えたものを今のフォルダへ貼る
        void PasteIntoCurrentFolder();

        /// @brief コピー・切り取り・貼り付け・名前の変更・削除のキー操作
        /// @note Project の窓にフォーカスがあるときだけ効く。
        void HandleFileShortcuts();

    private:
        GraphicsCore* dxCommon_ = nullptr;     // DirectX共通クラスへのポインタ

        std::filesystem::path rootPath_;        // 仮想ルート（プロジェクトの根）
        std::filesystem::path appAssetsPath_;   // Application/Assets パス
        std::filesystem::path engineAssetsPath_; // Engine/Assets パス
        std::filesystem::path currentPath_;     // 現在のパス

        bool isVisible_ = true;                 // 表示状態

        // UI設定
        float iconSize_ = 64.0f;                // アイコンのサイズ
        float padding_ = 8.0f;                  // アイコン間のパディング
        float textHeight_ = 40.0f;              // テキスト表示用の高さ
        float treeViewWidth_ = 200.0f;          // 左側のツリービューの幅

        // ダブルクリック検出用
        int selectedIndex_ = -1;                // 選択中のインデックス
        double lastClickTime_ = 0.0;            // 最後のクリック時刻
        int lastClickedIndex_ = -1;             // 最後にクリックされたインデックス
        int pressedIndex_ = -1;                 // 押したまま離していない項目のインデックス

        // 右ペイン表示データ
        std::vector<Entry> currentEntries_;

        // 絞り込みと表示形式
        char searchFilter_[64] = {};            // 名前の絞り込み
        Kind kindFilter_ = Kind::Any;           // 種類の絞り込み
        bool useListView_ = false;              // 一覧表示にするか
        std::filesystem::path selectedPath_;    // 選択中のエントリ
        std::filesystem::path pendingNavigate_; // フレームの最後に移る先（空なら移らない）

        // 参照しているファイルの控え（選択が変わったときだけ調べ直す）
        struct Reference {
            std::filesystem::path path;         // 参照している側のファイル
            Kind kind = Kind::Other;            // その種類
        };
        std::filesystem::path referencesFor_;   // どのアセットについて調べたか
        std::vector<Reference> references_;

        // 最後に読み直したときの AssetDatabase の番号
        uint64_t seenAssetRevision_ = 0;

        // 左ツリー展開アニメーション
        std::unordered_map<std::string, float> treeExpandAnimTime_;
        std::unordered_map<std::string, bool> treeExpandAnimOpening_;
        std::unordered_map<std::string, bool> treePendingClose_;
        float treeExpandAnimDuration_ = 0.16f;

        // PNGプレビューキャッシュ
        std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID3D12Resource>> pngPreviewCache_;
        std::unordered_map<std::string, PNGPreviewInfo> pngPreviewInfoCache_;

        // コピー／切り取りで控えたもの（空なら貼れない）
        std::vector<std::filesystem::path> clipboardPaths_;
        bool clipboardIsCut_ = false;

        // 選んでいるもの（selectedPath_ はそのうち最後に触ったもの＝インスペクタに出す 1 件）
        std::vector<std::filesystem::path> selection_;
        int selectionAnchor_ = -1;            ///< Shift での範囲選択の起点
        std::uint64_t selectionClickCount_ = 0; ///< 項目をクリックして選び直した回数
        std::vector<Entry> shownEntries_;     ///< このフレームに並べたもの（範囲選択が使う）
        bool entryHoveredThisFrame_ = false;  ///< このフレームに項目の上にマウスがあったか（空きの右クリックと分ける）

        // 名前を変える窓
        bool showRenameDialog_ = false;
        std::filesystem::path renameTarget_;
        char renameBuffer_[260] = {};
        std::string renameError_;

        // 削除の確認の窓
        bool showDeleteDialog_ = false;
        std::vector<std::filesystem::path> deleteTargets_;
        std::string deleteError_;
        bool deleteHasFolder_ = false;        ///< 消すものにフォルダが入っているか
        std::size_t deleteFileCount_ = 0;     ///< 消すフォルダの中のファイルの数（.meta は数えない）
        bool deleteHasEngineAsset_ = false;   ///< 消すものにエンジンのアセットが入っているか

        // 新しいフォルダを作る窓
        bool showNewFolderDialog_ = false;
        std::filesystem::path newFolderParent_;
        char newFolderName_[128] = {};
        std::string newFolderError_;

        // 新しいスクリプトを作る窓
        bool showNewScriptDialog_ = false;
        char newScriptName_[64] = {};        ///< クラス名（ファイル名にもなる）
        char newScriptFolder_[260] = {};     ///< 置き先（プロジェクトの根からの相対パス）
        std::string newScriptTemplate_;      ///< 選んでいる雛形の id
        std::string newScriptError_;         ///< 作れなかったときの訳
        bool openNewScriptAfterCreate_ = true; ///< 作ったら VS Code で開く

        // 新しいマテリアルを作る窓
        bool showNewMaterialDialog_ = false;
        char newMaterialName_[128] = {};
        bool newMaterialWithShader_ = true;  ///< シェーダの雛形も作る
        bool newMaterialForModel_ = false;   ///< 3D モデルに付けるマテリアルを作る
        std::string newMaterialError_;

        // 新しいシェーダーグラフを作る窓
        bool showNewShaderGraphDialog_ = false;
        bool newShaderGraphSubGraph_ = false; ///< サブグラフを作る
        char newShaderGraphName_[128] = {};
        int newShaderGraphTarget_ = 0; ///< 作るグラフの目標（`Editor::ShaderGraph::Target` の値）
        std::string newShaderGraphError_;

        // 新しいアニメーター設定を作る窓
        bool showNewAnimatorDialog_ = false;
        char newAnimatorName_[128] = {};
        std::string newAnimatorError_;

        // 新しいエフェクトを作る窓
        bool showNewEffectDialog_ = false;
        char newEffectName_[128] = {};
        std::string newEffectError_;

        // 新しいデカールを作る窓
        bool showNewDecalDialog_ = false;
        char newDecalName_[128] = {};
        std::string newDecalError_;

        // フォルダツリーキャッシュ（毎フレームのファイルシステムスキャンを抑止）
        std::unordered_map<std::string, bool> hasSubdirCache_;
        std::unordered_map<std::string, std::vector<std::filesystem::path>> treeDirCache_;
    };
}
