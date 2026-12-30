#include "pch.h"
#include "ProjectView.h"
#include "Utility/Path/ProjectPaths.h"
#include "Editor/External/ExternalCodeEditor.h"
#include "Editor/Script/ScriptTemplate.h"
#include "Editor/Project/AssetFileOperations.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Texture/TextureManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/String/CopyToBuffer.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiAll.h"
#include <imgui_internal.h>
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/ImGui/Widgets/ModalDialog.h"
#include "Editor/Inspector/DecalAssetInspector.h"
#include "Editor/Inspector/PrefabAssetInspector.h"
#include "Editor/Inspector/ModelImportInspector.h"
#include "Editor/Inspector/TextureImportInspector.h"
#include "Editor/Inspector/ShaderMaterialInspector.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/ShaderGraph/ShaderGraphAsset.h"
#include "Editor/ShaderGraph/ShaderGraphEditor.h"
#include "Editor/Animation/AnimatorEditor.h"
#include "Editor/Vfx/VfxEditor.h"
#include "Graphics/Asset/AssetInfo.h"
#endif
#include <algorithm>
#include <array>
#include <fstream>
#include <format>
#include <Windows.h>
#include <shellapi.h>

#ifdef CORE_EDITOR
namespace CoreEngine
{
    namespace
    {
        namespace Theme = Editor::Theme;

        /// @brief path が base そのものか、その下にあるか
        bool IsWithin(const std::filesystem::path& path, const std::filesystem::path& base)
        {
            const std::filesystem::path relative = path.lexically_normal().lexically_relative(base.lexically_normal());
            return !relative.empty() && *relative.begin() != "..";
        }

        /// @brief 無効にした項目の上にマウスがあるとき、使えない訳を出す
        void ExplainDisabled(bool enabled, const std::string& reason)
        {
            if (!enabled && !reason.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", reason.c_str());
            }
        }

        /// @brief 全部を名前の変更・移動・削除の対象にできるか（できなければ最初に引っかかった訳を返す）
        bool CanChangeAll(const std::vector<std::filesystem::path>& targets, std::string* outReason)
        {
            for (const std::filesystem::path& target : targets) {
                if (!Editor::AssetFileOperations::CanChange(target, outReason)) {
                    return false;
                }
            }
            return true;
        }

        /// @brief 種類ごとの記号と色
        struct KindStyle
        {
            const char* glyph;
            const char* label;
            ImVec4 color;
        };

        KindStyle StyleOf(ProjectView::Kind kind)
        {
            switch (kind) {
            case ProjectView::Kind::Folder:   return { "▸", "フォルダ",   Theme::kTextDim };
            case ProjectView::Kind::Model:    return { "▣", "モデル",     Theme::kAccentHover };
            case ProjectView::Kind::Texture:  return { "▤", "テクスチャ", Theme::kAccentHover };
            case ProjectView::Kind::Prefab:   return { "◈", "プレハブ",   Theme::kAccent };
            case ProjectView::Kind::Script:   return { "◇", "スクリプト", Theme::kScript };
            case ProjectView::Kind::Scene:    return { "▦", "シーン",     Theme::kWarm };
            case ProjectView::Kind::Audio:    return { "♪", "音",         Theme::kOk };
            case ProjectView::Kind::Material: return { "◍", "マテリアル", Theme::kTextDim };
            case ProjectView::Kind::Shader:   return { "▧", "シェーダ",   Theme::kTextDim };
            case ProjectView::Kind::ShaderGraph: return { "◆", "シェーダーグラフ", Theme::kAccentHover };
            case ProjectView::Kind::Animator: return { "◎", "アニメーター設定", Theme::kWarm };
            case ProjectView::Kind::VisualEffect: return { "▽", "エフェクト", Theme::kWarm };
            case ProjectView::Kind::Decal:    return { "◪", "デカール",   Theme::kAccentHover };
            case ProjectView::Kind::LightProfile: return { "☼", "配光", Theme::kWarm };
            case ProjectView::Kind::Data:     return { "▤", "データ",     Theme::kTextMute };
            default: break;
            }
            return { "▫", "その他", Theme::kTextMute };
        }

        /// @brief 絞り込みに出す種類の並び
        constexpr std::array<ProjectView::Kind, 7> kFilterKinds = {
            ProjectView::Kind::Model,
            ProjectView::Kind::Texture,
            ProjectView::Kind::Prefab,
            ProjectView::Kind::Script,
            ProjectView::Kind::Scene,
            ProjectView::Kind::Audio,
            ProjectView::Kind::Data,
        };

        /// @brief 拡張子から種類を決める
        ProjectView::Kind ClassifyKind(const std::filesystem::path& path, bool isDirectory)
        {
            if (isDirectory) {
                return ProjectView::Kind::Folder;
            }

            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                [](unsigned char c) { return static_cast<char>(::tolower(c)); });

            if (ext == ".obj" || ext == ".fbx" || ext == ".gltf" || ext == ".glb") {
                return ProjectView::Kind::Model;
            }
            if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp"
                || ext == ".tga" || ext == ".dds" || ext == ".hdr") {
                return ProjectView::Kind::Texture;
            }
            if (ext == ".prefab") {
                return ProjectView::Kind::Prefab;
            }
            if (ext == ".as") {
                return ProjectView::Kind::Script;
            }
            if (ext == ".scene") {
                return ProjectView::Kind::Scene;
            }
            if (ext == ".wav" || ext == ".mp3" || ext == ".ogg") {
                return ProjectView::Kind::Audio;
            }
            if (ext == ".mtl" || ext == ".mat" || ext == ".material") {
                return ProjectView::Kind::Material;
            }
            if (ext == ".hlsl" || ext == ".hlsli" || ext == ".cso") {
                return ProjectView::Kind::Shader;
            }
            if (ext == ".shadergraph" || ext == ".shadersubgraph") {
                return ProjectView::Kind::ShaderGraph;
            }
            if (ext == ".animator") {
                return ProjectView::Kind::Animator;
            }
            if (ext == ".vfx") {
                return ProjectView::Kind::VisualEffect;
            }
            if (ext == ".decal") {
                return ProjectView::Kind::Decal;
            }
            if (ext == ".ies") {
                return ProjectView::Kind::LightProfile;
            }
            if (ext == ".json" || ext == ".csv") {
                return ProjectView::Kind::Data;
            }
            return ProjectView::Kind::Other;
        }

        /// @brief アニメーター設定を選んだときの欄
        void DrawAnimatorFile(const std::filesystem::path& file)
        {
            if (ClassifyKind(file, false) != ProjectView::Kind::Animator) {
                return;
            }
            UI::Separator();
            if (ImGui::Button("アニメーターで開く")) {
                Editor::AnimatorEditor::Get().Open(file);
            }
            UI::Hint("ダブルクリックでも開けます。Animator の「設定」の欄へドラッグすると、その設定で動きます。");
        }

        /// @brief エフェクトを選んだときの欄
        void DrawEffectFile(const std::filesystem::path& file)
        {
            if (ClassifyKind(file, false) != ProjectView::Kind::VisualEffect) {
                return;
            }
            UI::Separator();
            if (ImGui::Button("VFX エディタで開く")) {
                Editor::VfxEditor::Get().Open(file);
            }
            UI::Hint("ダブルクリックでも開けます。シーンへドラッグすると、このエフェクトを再生するオブジェクトを置きます。");
        }

        /// @brief シェーダーグラフと、グラフが作ったシェーダを選んだときの欄
        void DrawShaderGraphFile(const std::filesystem::path& file)
        {
            namespace Graph = Editor::ShaderGraph;
            if (ClassifyKind(file, false) == ProjectView::Kind::ShaderGraph) {
                UI::Separator();
                if (ImGui::Button("シェーダーグラフで開く")) {
                    Graph::ShaderGraphEditor::Get().Open(file);
                }
                if (Graph::IsSubGraphFile(file)) {
                    UI::Hint("サブグラフです。ダブルクリックでも開けます。シェーダーグラフの窓へドラッグするとノードとして置けます。"
                             "保存すると、使っているグラフのシェーダを作り直します。");
                } else {
                    UI::Hint("ダブルクリックでも開けます。保存すると、隣のシェーダ（名前.Graph.PS.hlsl か 名前.Graph.CS.hlsl）を作り直します。");
                }
                return;
            }
            if (!Graph::IsGeneratedShaderPath(file)) {
                return;
            }
            static std::filesystem::path cachedFile;
            static std::string cachedSource;
            if (cachedFile != file) {
                cachedFile = file;
                cachedSource = Graph::ReadSourceGraph(file);
            }
            UI::Separator();
            ImGui::TextColored(Theme::kWarm, "シェーダーグラフが作ったファイルです");
            UI::Hint("手で直しても、グラフを保存すると書き戻ります。");
            if (!cachedSource.empty() && ImGui::Button("元のグラフを開く")) {
                Graph::ShaderGraphEditor::Get().Open(ProjectPaths::Resolve(cachedSource));
            }
        }

        /// @brief 小文字にした文字列
        std::string ToLower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                [](unsigned char c) { return static_cast<char>(::tolower(c)); });
            return text;
        }
    }

    void ProjectView::Initialize(GraphicsCore* dxCommon)
    {
        dxCommon_ = dxCommon;

        // 仮想ルートはプロジェクトの根。その下にプロジェクトとエンジンのアセットを並べる
        rootPath_ = ProjectPaths::ProjectRoot();
        appAssetsPath_ = ProjectPaths::Resolve("Application/Assets");
        engineAssetsPath_ = ProjectPaths::Resolve("Engine/Assets");
        currentPath_ = rootPath_;

        currentEntries_ = GetCurrentDirectoryContents();
    }

    void ProjectView::Update()
    {
        if (!isVisible_) {
            return;
        }

        // AssetDatabase に登録が増えたら、表示中のフォルダを読み直す
        const uint64_t assetRevision = AssetDatabase::GetInstance().GetRevision();
        if (assetRevision != seenAssetRevision_) {
            seenAssetRevision_ = assetRevision;
            LeaveMissingFolder();
            currentEntries_ = GetCurrentDirectoryContents();
            hasSubdirCache_.clear();
            treeDirCache_.clear();
        }

        // ウィンドウを開始
        if (ImGui::Begin("Project", &isVisible_, ImGuiWindowFlags_NoCollapse)) {

            // パンくずリスト表示
            DrawBreadcrumb();

            // 検索と種類の絞り込み
            DrawFilterBar();

            UI::Separator();

            // 2カラムレイアウト（左：フォルダツリー、右：グリッドビュー）
            ImGui::BeginChild("LeftPanel", ImVec2(treeViewWidth_, 0.0f), true);
            {
                // フォルダツリーを描画
                DrawFolderTree(rootPath_);
            }
            ImGui::EndChild();

            UI::SameLine();

            HandleFileShortcuts();

            // 右側の一覧
            ImGui::BeginChild("RightPanel", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
            {
                const std::vector<Entry> shown = FilterEntries(currentEntries_);
                shownEntries_ = shown;
                entryHoveredThisFrame_ = false;
                if (useListView_) {
                    DrawListLayout(shown);
                } else {
                    DrawGridLayout(shown);
                }
                DrawCreateContextMenu();
            }
            ImGui::EndChild();
        }
        ImGui::End();

        DrawNewScriptDialog();
        DrawNewMaterialDialog();
        DrawNewShaderGraphDialog();
        DrawNewAnimatorDialog();
        DrawNewEffectDialog();
        DrawNewDecalDialog();
        DrawRenameDialog();
        DrawDeleteDialog();
        DrawNewFolderDialog();

        // 描画中に頼まれた移動をここで行う
        ApplyPendingNavigation();
    }

    void ProjectView::DrawFilterBar()
    {
        // 1 行目：名前の絞り込みと表示形式
        const float toggleWidth = UI::Bar::ButtonWidth("グリッド") + UI::Bar::ButtonWidth("一覧") + 6.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - toggleWidth - 8.0f);
        ImGui::InputTextWithHint("##project_search", "名前で絞り込み...",
            searchFilter_, sizeof(searchFilter_));

        UI::SameLine(0.0f, 8.0f);
        if (UI::Bar::Button("＋ 作成", false, "スクリプトを作る")) { OpenNewScriptDialog(); }
        UI::SameLine(0.0f, 8.0f);
        if (UI::Bar::Button("グリッド", !useListView_)) { useListView_ = false; }
        UI::SameLine(0.0f, 4.0f);
        if (UI::Bar::Button("一覧", useListView_)) { useListView_ = true; }

        // 2 行目：種類の絞り込み（幅が足りなくなったら折り返す）
        const auto keepOnLine = [](float width) {
            const float rightEdge = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            if (ImGui::GetItemRectMax().x + 4.0f + width < rightEdge) {
                UI::SameLine(0.0f, 4.0f);
            }
            };

        if (UI::Bar::Button("すべて", kindFilter_ == Kind::Any)) {
            kindFilter_ = Kind::Any;
        }
        for (const Kind kind : kFilterKinds) {
            const KindStyle style = StyleOf(kind);
            keepOnLine(UI::Bar::ButtonWidth(style.label));
            if (UI::Bar::Button(style.label, kindFilter_ == kind)) {
                kindFilter_ = (kindFilter_ == kind) ? Kind::Any : kind;
            }
        }

        const std::string countText = std::format("{} 件", currentEntries_.size());
        keepOnLine(ImGui::CalcTextSize(countText.c_str()).x + 8.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(Theme::kTextMute, "%s", countText.c_str());
    }

    std::vector<ProjectView::Entry> ProjectView::FilterEntries(const std::vector<Entry>& entries) const
    {
        const std::string query = ToLower(searchFilter_);
        if (query.empty() && kindFilter_ == Kind::Any) {
            return entries;
        }

        std::vector<Entry> result;
        for (const Entry& entry : entries) {
            // フォルダは種類で絞っても残す（潜れなくなるため）
            if (kindFilter_ != Kind::Any && !entry.isDirectory && entry.kind != kindFilter_) {
                continue;
            }
            if (!query.empty() && ToLower(entry.name).find(query) == std::string::npos) {
                continue;
            }
            result.push_back(entry);
        }
        return result;
    }

    void ProjectView::Finalize()
    {
        Editor::PrefabAssetInspector::Release();
        pngPreviewCache_.clear();
        pngPreviewInfoCache_.clear();
    }

    std::vector<ProjectView::Entry> ProjectView::GetCurrentDirectoryContents()
    {
        // 仮想ルート：Application/Assets と Engine/Assets のみ表示
        if (currentPath_ == rootPath_) {
            std::vector<Entry> entries;
            auto addRoot = [&](const std::filesystem::path& path, const std::string& label) {
                if (!std::filesystem::exists(path)) return;
                Entry e;
                e.name = label;
                e.path = path;
                e.isDirectory = true;
                e.kind = Kind::Folder;
                entries.push_back(e);
            };
            addRoot(appAssetsPath_, "Application");
            addRoot(engineAssetsPath_, "Engine");
            return entries;
        }

        std::vector<Entry> entries;

        try {
            for (const auto& entry : std::filesystem::directory_iterator(currentPath_)) {
                // .meta ファイルは非表示にする
                if (!entry.is_directory() && entry.path().extension() == ".meta") {
                    continue;
                }

                Entry e;
                e.name = Logger::GetInstance().PathToUtf8(entry.path().filename());
                e.path = entry.path();
                e.isDirectory = entry.is_directory();
                e.kind = ClassifyKind(e.path, e.isDirectory);
                entries.push_back(e);
            }

            // ディレクトリを先に、次にファイルをアルファベット順にソート
            std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
                if (a.isDirectory != b.isDirectory) {
                    return a.isDirectory; // ディレクトリを優先
                }
                return a.name < b.name;
                });
        }
        catch (const std::exception& e) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System, "{}", "Failed to read directory: " + std::string(e.what()));
        }

        return entries;
    }

    void ProjectView::NavigateToDirectory(const std::filesystem::path& path)
    {
        // 実際の移動はフレームの最後まで遅らせる。
        // 移動はフォルダツリーのキャッシュを捨てるので、ツリーをなぞっている最中に
        // 呼ぶと、走査中の配列がその場で消える。
        pendingNavigate_ = path;
    }

    void ProjectView::ApplyPendingNavigation()
    {
        if (pendingNavigate_.empty()) {
            return;
        }

        const std::filesystem::path path = pendingNavigate_;
        pendingNavigate_.clear();

        if (!std::filesystem::exists(path) || !std::filesystem::is_directory(path) || path == currentPath_) {
            return;
        }

        currentPath_ = path;
        currentEntries_ = GetCurrentDirectoryContents();
        selectedIndex_ = -1;
        hasSubdirCache_.clear();
        treeDirCache_.clear();
    }

    void ProjectView::LeaveMissingFolder()
    {
        std::error_code ec;
        std::filesystem::path folder = currentPath_;
        while (folder != rootPath_ && !std::filesystem::is_directory(folder, ec)) {
            // Assets の一番上より外へは出ず、仮想ルートへ戻る
            if (folder == appAssetsPath_ || folder == engineAssetsPath_ || folder.parent_path() == folder) {
                folder = rootPath_;
                break;
            }
            folder = folder.parent_path();
        }
        if (folder == currentPath_) {
            return;
        }
        currentPath_ = folder;
        selectedIndex_ = -1;
    }

    void ProjectView::FollowRenamedFolder(const std::filesystem::path& before, const std::filesystem::path& after)
    {
        if (!IsWithin(currentPath_, before)) {
            return;
        }
        const std::filesystem::path inside = currentPath_.lexically_normal().lexically_relative(before.lexically_normal());
        currentPath_ = (inside == ".") ? after : after / inside;
    }

    void ProjectView::NavigateUp()
    {
        if (currentPath_ == rootPath_) return;

        // 両アセットルートからは仮想ルートに戻る
        if (currentPath_ == appAssetsPath_ || currentPath_ == engineAssetsPath_) {
            NavigateToDirectory(rootPath_);
            return;
        }

        if (currentPath_.has_parent_path()) {
            NavigateToDirectory(currentPath_.parent_path());
        }
    }

    void ProjectView::RebuildReferences(const std::filesystem::path& assetPath)
    {
        referencesFor_ = assetPath;
        references_.clear();
        if (assetPath.empty() || std::filesystem::is_directory(assetPath)) {
            return;
        }

        // GUID とファイル名の両方で探す（参照はどちらの形でも書かれるため）
        std::vector<std::string> needles;
        if (const std::string guid = AssetDatabase::GetInstance().GetGUID(assetPath); !guid.empty()) {
            needles.push_back(guid);
        }
        needles.push_back(Logger::GetInstance().PathToUtf8(assetPath.filename()));

        // 参照を書ける形式のファイルだけを開く
        const auto isSearchable = [](const std::filesystem::path& path) {
            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                [](unsigned char c) { return static_cast<char>(::tolower(c)); });
            return ext == ".json" || ext == ".prefab" || ext == ".as" || ext == ".csv" || ext == ".mtl";
            };

        std::error_code error;
        for (const std::filesystem::path& root : { appAssetsPath_, engineAssetsPath_ }) {
            if (!std::filesystem::exists(root, error)) {
                continue;
            }
            for (std::filesystem::recursive_directory_iterator it(root, error), last; it != last; it.increment(error)) {
                if (error) {
                    break;
                }
                if (!it->is_regular_file(error) || !isSearchable(it->path()) || it->path() == assetPath) {
                    continue;
                }

                std::ifstream file(it->path(), std::ios::binary);
                if (!file) {
                    continue;
                }
                const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

                for (const std::string& needle : needles) {
                    if (text.find(needle) != std::string::npos) {
                        references_.push_back({ it->path(), ClassifyKind(it->path(), false) });
                        break;
                    }
                }
            }
        }

        std::sort(references_.begin(), references_.end(),
            [](const Reference& a, const Reference& b) { return a.path < b.path; });
    }

    void ProjectView::DrawSelectedAssetInspector()
    {
        if (selectedPath_.empty()) {
            return;
        }

        const bool isDirectory = std::filesystem::is_directory(selectedPath_);
        const KindStyle style = StyleOf(ClassifyKind(selectedPath_, isDirectory));
        const std::string name = Logger::GetInstance().PathToUtf8(selectedPath_.filename());

        ImGui::TextColored(style.color, "%s", style.glyph);
        UI::SameLine(0.0f, 6.0f);
        ImGui::TextUnformatted(name.c_str());
        UI::SameLine(0.0f, 10.0f);
        ImGui::TextColored(Theme::kTextMute, "%s", style.label);

        if (isDirectory) {
            Editor::PrefabAssetInspector::Release();
            return;
        }

        // プレハブとマテリアルは中身を、画像とモデルは取り込み設定を編集できるように出す
        Editor::PrefabAssetInspector::Draw(selectedPath_);
        Editor::ShaderMaterialInspector::DrawFile(selectedPath_);
        Editor::TextureImportInspector::DrawFile(selectedPath_);
        Editor::ModelImportInspector::DrawFile(selectedPath_);
        Editor::DecalAssetInspector::DrawFile(selectedPath_);
        DrawShaderGraphFile(selectedPath_);
        DrawAnimatorFile(selectedPath_);
        DrawEffectFile(selectedPath_);

        UI::Separator();
        UI::SectionHeader("アセット情報");

        const std::string guid = AssetDatabase::GetInstance().GetGUID(selectedPath_);
        const auto field = [](const char* label, const std::string& value, const ImVec4& color) {
            ImGui::TextColored(Theme::kTextDim, "%s", label);
            UI::SameLine(110.0f);
            ImGui::TextColored(color, "%s", value.c_str());
            };

        field("GUID", guid.empty() ? "—（登録されていません）" : guid,
            guid.empty() ? Theme::kTextMute : Theme::kText);
        if (!guid.empty() && ImGui::IsItemClicked()) {
            ImGui::SetClipboardText(guid.c_str());
        }
        if (!guid.empty()) {
            UI::Tooltip("クリックで GUID をコピー");
        }

        field("パス", GetRelativePath(selectedPath_), Theme::kText);

        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(selectedPath_, error);
        field("サイズ", error ? std::string("—")
            : (size >= 1024 * 1024 ? std::format("{:.1f} MB", static_cast<double>(size) / (1024.0 * 1024.0))
                : std::format("{:.1f} KB", static_cast<double>(size) / 1024.0)),
            Theme::kText);

        // 参照している場所（選択が変わったときだけ探し直す）
        if (referencesFor_ != selectedPath_) {
            RebuildReferences(selectedPath_);
        }

        UI::Separator();
        UI::SectionHeader("参照している場所");

        if (references_.empty()) {
            UI::Hint("どこからも参照されていません");
            return;
        }

        for (size_t i = 0; i < references_.size(); ++i) {
            const Reference& reference = references_[i];
            const KindStyle referenceStyle = StyleOf(reference.kind);

            ImGui::PushID(static_cast<int>(i));
            ImGui::TextColored(referenceStyle.color, "%s", referenceStyle.glyph);
            UI::SameLine(0.0f, 6.0f);
            if (ImGui::Selectable(GetRelativePath(reference.path).c_str())) {
                // その場所を Project で開く
                NavigateToDirectory(reference.path.parent_path());
                selectedPath_ = reference.path;
            }
            ImGui::PopID();
        }
    }

    void ProjectView::DrawGridLayout(const std::vector<Entry>& entries)
    {
        if (entries.empty()) {
            UI::Hint("該当するアセットがありません");
            return;
        }

        const ImGuiStyle& style = ImGui::GetStyle();
        const float windowVisibleX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;

        const float itemWidth = iconSize_ + padding_ * 2.0f;
        const float itemHeight = iconSize_ + textHeight_ + padding_ * 2.0f;

        for (size_t i = 0; i < entries.size(); ++i) {
            const Entry& entry = entries[i];

            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginGroup();

            // 選択中の下地
            if (IsSelected(entry.path)) {
                const ImVec2 rectMin = ImGui::GetCursorScreenPos();
                const ImVec2 rectMax = ImVec2(rectMin.x + itemWidth, rectMin.y + itemHeight);
                ImGui::GetWindowDrawList()->AddRectFilled(rectMin, rectMax,
                    ImGui::GetColorU32(Theme::kAccentMuted), 4.0f);
            }

            ImGui::Dummy(ImVec2(padding_, padding_));
            DrawIcon(entry);

            // 名前は 2 行まで。あふれる分は省略する
            std::string displayName = entry.name;
            const float textWidth = itemWidth - padding_ * 2.0f;
            const float maxHeight = ImGui::GetTextLineHeight() * 2.0f;
            ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + textWidth);
            if (ImGui::CalcTextSize(displayName.c_str(), nullptr, false, textWidth).y > maxHeight) {
                for (size_t maxLen = displayName.size(); maxLen > 3; --maxLen) {
                    const std::string truncated = displayName.substr(0, maxLen - 3) + "...";
                    if (ImGui::CalcTextSize(truncated.c_str(), nullptr, false, textWidth).y <= maxHeight) {
                        displayName = truncated;
                        break;
                    }
                }
            }
            const ImVec2 textSize = ImGui::CalcTextSize(displayName.c_str(), nullptr, false, textWidth);
            if (const float textOffsetX = (itemWidth - textSize.x) * 0.5f; textOffsetX > 0.0f) {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + textOffsetX);
            }
            ImGui::TextUnformatted(displayName.c_str());
            ImGui::PopTextWrapPos();

            ImGui::EndGroup();

            if (ImGui::IsItemHovered() && displayName != entry.name) {
                ImGui::SetTooltip("%s", entry.name.c_str());
            }
            HandleEntryInteraction(entry, static_cast<int>(i));

            // 次の項目を同じ行に配置（ウィンドウ幅を超える場合は改行）
            const float nextItemX = ImGui::GetItemRectMax().x + style.ItemSpacing.x + itemWidth;
            if (i + 1 < entries.size() && nextItemX < windowVisibleX) {
                UI::SameLine();
            }

            ImGui::PopID();
        }
    }

    void ProjectView::DrawListLayout(const std::vector<Entry>& entries)
    {
        if (entries.empty()) {
            UI::Hint("該当するアセットがありません");
            return;
        }

        constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg
            | ImGuiTableFlags_BordersInnerV
            | ImGuiTableFlags_ScrollY;

        if (auto table = UI::Scope::TableScope("##project_list", 3, flags)) {
            ImGui::TableSetupColumn("名前", ImGuiTableColumnFlags_WidthStretch, 0.55f);
            ImGui::TableSetupColumn("種類", ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableSetupColumn("GUID", ImGuiTableColumnFlags_WidthStretch, 0.45f);
            ImGui::TableHeadersRow();

            AssetDatabase& assets = AssetDatabase::GetInstance();
            for (size_t i = 0; i < entries.size(); ++i) {
                const Entry& entry = entries[i];
                const KindStyle style = StyleOf(entry.kind);

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(i));

                ImGui::TextColored(style.color, "%s", style.glyph);
                UI::SameLine(0.0f, 6.0f);
                ImGui::Selectable(entry.name.c_str(), IsSelected(entry.path),
                    ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
                HandleEntryInteraction(entry, static_cast<int>(i));

                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(Theme::kTextMute, "%s", style.label);

                ImGui::TableSetColumnIndex(2);
                const std::string guid = entry.isDirectory ? std::string{} : assets.GetGUID(entry.path);
                ImGui::TextColored(Theme::kTextMute, "%s", guid.empty() ? "—" : guid.c_str());

                ImGui::PopID();
            }
        }
    }

    void ProjectView::HandleEntryInteraction(const Entry& entry, int index)
    {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup)) {
            entryHoveredThisFrame_ = true;
        }

        // 押して離したら選択（ドラッグしたときは選択を変えない）、ダブルクリックで潜る / 開く
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)) {
            const double now = ImGui::GetTime();
            if (lastClickedIndex_ == index && (now - lastClickTime_) < 0.3) {
                if (entry.isDirectory) {
                    NavigateToDirectory(entry.path);
                } else {
                    OpenFile(entry.path);
                }
                lastClickedIndex_ = -1;
                lastClickTime_ = 0.0;
                pressedIndex_ = -1;
            } else {
                pressedIndex_ = index;
                lastClickedIndex_ = index;
                lastClickTime_ = now;
            }
        }
        if (pressedIndex_ == index && ImGui::IsMouseReleased(0)) {
            if (!ImGui::IsMouseDragPastThreshold(0)) {
                selectedIndex_ = index;
                UpdateSelection(entry, index);
            }
            pressedIndex_ = -1;
        }

        DrawEntryContextMenu(entry);

        if (entry.isDirectory) {
            return;
        }

        // 受け口の型は種類で決まる
        const char* payloadType = nullptr;
        const char* payloadLabel = nullptr;
        switch (entry.kind) {
        case Kind::Texture: payloadType = "TEXTURE_FILE"; payloadLabel = "テクスチャ"; break;
        case Kind::Model:   payloadType = "MODEL_FILE";   payloadLabel = "モデル";     break;
        case Kind::Audio:   payloadType = "AUDIO_FILE";   payloadLabel = "音";         break;
        case Kind::Prefab:  payloadType = "PREFAB_FILE";  payloadLabel = "プレハブ";   break;
        case Kind::Material: payloadType = "MATERIAL_FILE"; payloadLabel = "マテリアル"; break;
        case Kind::Animator: payloadType = Editor::AnimatorEditor::kControllerPayload; payloadLabel = "アニメーター設定"; break;
        case Kind::VisualEffect: payloadType = Editor::VfxEditor::kEffectPayload; payloadLabel = "エフェクト"; break;
        case Kind::Decal:   payloadType = Editor::DecalAssetInspector::kPayload; payloadLabel = "デカール"; break;
        case Kind::LightProfile: payloadType = "LIGHT_PROFILE_FILE"; payloadLabel = "配光"; break;
        case Kind::ShaderGraph:
            if (Editor::ShaderGraph::IsSubGraphFile(entry.path)) {
                payloadType = Editor::ShaderGraph::ShaderGraphEditor::kSubGraphPayload;
                payloadLabel = "サブグラフ";
            }
            break;
        default: break;
        }
        if (!payloadType) {
            return;
        }

        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            const std::string filename = Logger::GetInstance().PathToUtf8(entry.path.filename());
            // サブグラフは Application/Assets からのパスを、ほかはファイル名を渡す
            const std::string data = entry.kind == Kind::ShaderGraph ? Editor::ShaderGraph::ToAssetText(entry.path) : filename;
            ImGui::SetDragDropPayload(payloadType, data.c_str(), data.size() + 1);
            const KindStyle style = StyleOf(entry.kind);
            ImGui::TextColored(style.color, "%s", style.glyph);
            UI::SameLine(0.0f, 6.0f);
            ImGui::Text("%s: %s", payloadLabel, filename.c_str());
            ImGui::EndDragDropSource();
        }
    }

    void ProjectView::DrawIcon(const Entry& entry)
    {
        // テクスチャは実物を縮めて出す
        if (entry.kind == Kind::Texture) {
            const PNGPreviewInfo preview = GetPNGPreview(entry.path);
            if (preview.gpuHandle.ptr != 0) {
                const float offsetX = (iconSize_ - preview.width) * 0.5f;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + padding_
                    + (offsetX > 0.0f ? offsetX : 0.0f));
                ImGui::Image((ImTextureID)preview.gpuHandle.ptr,
                    ImVec2(preview.width, preview.height));
                return;
            }
        }

        const KindStyle style = StyleOf(entry.kind);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 min(origin.x + padding_, origin.y);
        const ImVec2 max(min.x + iconSize_, min.y + iconSize_);
        ImDrawList* draw = ImGui::GetWindowDrawList();

        if (entry.isDirectory) {
            // フォルダは形で描く（つまみ＋本体）
            const float tabWidth = iconSize_ * 0.42f;
            const float tabHeight = iconSize_ * 0.14f;
            const float top = min.y + iconSize_ * 0.18f;
            const ImU32 color = ImGui::GetColorU32(Theme::kWarm);
            draw->AddRectFilled(ImVec2(min.x + 6.0f, top),
                ImVec2(min.x + 6.0f + tabWidth, top + tabHeight * 2.0f), color, 3.0f);
            draw->AddRectFilled(ImVec2(min.x + 6.0f, top + tabHeight),
                ImVec2(max.x - 6.0f, max.y - iconSize_ * 0.18f), color, 4.0f);
        } else {
            // ファイルは種類ごとの記号を沈んだ面の上に描く
            draw->AddRectFilled(min, max, ImGui::GetColorU32(Theme::kField), 6.0f);
            draw->AddRect(min, max, ImGui::GetColorU32(Theme::kOutline), 6.0f);

            const float glyphSize = iconSize_ * 0.5f;
            const ImVec2 measured = ImGui::GetFont()->CalcTextSizeA(glyphSize, FLT_MAX, 0.0f, style.glyph);
            draw->AddText(ImGui::GetFont(), glyphSize,
                ImVec2(min.x + (iconSize_ - measured.x) * 0.5f, min.y + (iconSize_ - measured.y) * 0.5f),
                ImGui::GetColorU32(style.color), style.glyph);
        }

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + padding_);
        ImGui::Dummy(ImVec2(iconSize_, iconSize_));
    }

    void ProjectView::DrawFolderTree(const std::filesystem::path& path, int depth)
    {
        // ツリーの枝線は ImGui が描かないので、DrawList へ自前で引く
        const ImU32 treeLineColor = ImGui::GetColorU32(ImVec4(0.40f, 0.40f, 0.40f, 1.0f));

        // 開閉アニメーションの α を進めて返す。終わったら状態を捨てる
        auto updateExpandAlpha = [this](const std::filesystem::path& nodePath) {
            std::string key = nodePath.generic_string();

            auto it = treeExpandAnimTime_.find(key);
            if (it == treeExpandAnimTime_.end()) {
                return 1.0f;
            }

            it->second += ImGui::GetIO().DeltaTime;
            float duration = (treeExpandAnimDuration_ > 0.0f) ? treeExpandAnimDuration_ : 0.01f;
            float t = std::clamp(it->second / duration, 0.0f, 1.0f);
            float eased = t * t * (3.0f - 2.0f * t);

            bool opening = true;
            auto dirIt = treeExpandAnimOpening_.find(key);
            if (dirIt != treeExpandAnimOpening_.end()) {
                opening = dirIt->second;
            }

            float alpha = opening ? eased : (1.0f - eased);
            if (t >= 1.0f) {
                treeExpandAnimTime_.erase(it);
                treeExpandAnimOpening_.erase(key);
                if (!opening) {
                    treePendingClose_.erase(key);
                    return 0.0f;
                }
                return 1.0f;
            }

            return alpha;
        };

        auto hasSubdirectories = [this](const std::filesystem::path& dirPath) {
            std::string key = dirPath.generic_string();
            auto it = hasSubdirCache_.find(key);
            if (it != hasSubdirCache_.end()) {
                return it->second;
            }
            bool result = false;
            try {
                for (const auto& subEntry : std::filesystem::directory_iterator(dirPath)) {
                    if (subEntry.is_directory()) {
                        result = true;
                        break;
                    }
                }
            } catch (...) {}
            hasSubdirCache_[key] = result;
            return result;
        };

        auto drawFolderNode = [&](const std::filesystem::path& nodePath, const std::string& nodeLabel, bool defaultOpen) {
            bool hasChildren = hasSubdirectories(nodePath);
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
            if (nodePath == currentPath_) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            if (defaultOpen) {
                flags |= ImGuiTreeNodeFlags_DefaultOpen;
            }
            if (!hasChildren) {
                flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            }

            std::string nodeKey = nodePath.generic_string();

            ImVec2 cursorBeforeNode = ImGui::GetCursorScreenPos();
            bool nodeOpenRaw = ImGui::TreeNodeEx(nodeLabel.c_str(), flags);

            if (depth > 0) {
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                ImVec2 itemMin = ImGui::GetItemRectMin();
                ImVec2 itemMax = ImGui::GetItemRectMax();
                float centerY = (itemMin.y + itemMax.y) * 0.5f;
                float indentSpacing = ImGui::GetStyle().IndentSpacing;
                float branchX = cursorBeforeNode.x - indentSpacing * 0.5f;
                float textStartX = itemMin.x - 4.0f;
                drawList->AddLine(ImVec2(branchX, centerY), ImVec2(textStartX, centerY), treeLineColor, 1.0f);
            // 開閉が切り替わった瞬間にアニメーションの起点を記録する
            }
            if (ImGui::IsItemToggledOpen()) {
                treeExpandAnimTime_[nodeKey] = 0.0f;
                treeExpandAnimOpening_[nodeKey] = nodeOpenRaw;
                if (!nodeOpenRaw && hasChildren) {
                    treePendingClose_[nodeKey] = true;
                } else {
                    treePendingClose_.erase(nodeKey);
                }
            }

            if (ImGui::IsItemClicked()) {
                NavigateToDirectory(nodePath);
            }
            DrawFolderContextMenu(nodePath);

            bool pendingClose = false;
            auto pendingIt = treePendingClose_.find(nodeKey);
            if (pendingIt != treePendingClose_.end()) {
                pendingClose = pendingIt->second;
            }

            bool showChildren = hasChildren && (nodeOpenRaw || pendingClose);
            if (!showChildren) {
                return;
            // 閉じるアニメーション中は子を描き続ける必要があるので、
            // ImGui の開閉状態（nodeOpenRaw）とは別に pendingClose を見る
            }

            float childrenAlpha = updateExpandAlpha(nodePath);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * childrenAlpha);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (1.0f - childrenAlpha) * ImGui::GetTextLineHeightWithSpacing());

            if (nodeOpenRaw) {
                DrawFolderTree(nodePath, depth + 1);
                ImGui::TreePop();
            } else {
                ImGui::Indent();
                DrawFolderTree(nodePath, depth + 1);
                ImGui::Unindent();
            }

            ImGui::PopStyleVar();
        };

        try {
            if (path == rootPath_) {
                // 開いているフォルダを含む根（その根そのものを開いているときも）は開いておく
                if (std::filesystem::exists(appAssetsPath_)) {
                    drawFolderNode(appAssetsPath_, "Application", IsWithin(currentPath_, appAssetsPath_));
                }
                if (std::filesystem::exists(engineAssetsPath_)) {
                    drawFolderNode(engineAssetsPath_, "Engine", IsWithin(currentPath_, engineAssetsPath_));
                }
                return;
            }

            std::string cacheKey = path.generic_string();
            auto cacheIt = treeDirCache_.find(cacheKey);
            if (cacheIt == treeDirCache_.end()) {
                std::vector<std::filesystem::path> dirs;
                for (const auto& entry : std::filesystem::directory_iterator(path)) {
                    if (entry.is_directory()) {
                        dirs.push_back(entry.path());
                    }
                }
                std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b) {
                    return a.filename().string() < b.filename().string();
                });
                treeDirCache_[cacheKey] = std::move(dirs);
                cacheIt = treeDirCache_.find(cacheKey);
            // 兄弟ノードを縦線でつなぐため、描画中に上下端を集めておく
            }
            const std::vector<std::filesystem::path>& directories = cacheIt->second;

            bool hasVerticalLineRange = false;
            float verticalLineX = 0.0f;
            float verticalLineMinY = 0.0f;
            float verticalLineMaxY = 0.0f;
            float indentSpacing = ImGui::GetStyle().IndentSpacing;

            for (const auto& dir : directories) {
                ImVec2 nodePosBefore = ImGui::GetCursorScreenPos();
                drawFolderNode(dir, dir.filename().string(), false);

                if (depth > 0) {
                    ImVec2 itemMin = ImGui::GetItemRectMin();
                    ImVec2 itemMax = ImGui::GetItemRectMax();
                    float branchX = nodePosBefore.x - indentSpacing * 0.5f;

                    if (!hasVerticalLineRange) {
                        hasVerticalLineRange = true;
                        verticalLineX = branchX;
                        verticalLineMinY = itemMin.y;
                        verticalLineMaxY = itemMax.y;
                    } else {
                        verticalLineMinY = (std::min)(verticalLineMinY, itemMin.y);
                        verticalLineMaxY = (std::max)(verticalLineMaxY, itemMax.y);
                    }
                }
            }

            if (hasVerticalLineRange) {
                ImGui::GetWindowDrawList()->AddLine(
                    ImVec2(verticalLineX, verticalLineMinY),
                    ImVec2(verticalLineX, verticalLineMaxY),
                    treeLineColor,
                    1.0f);
            }
        }
        catch (const std::exception& e) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System, "{}", "Failed to draw folder tree: " + std::string(e.what()));
        }
    }

    void ProjectView::DrawBreadcrumb()
    {
        // 「Assets」ボタン（仮想ルートに戻る）
        if (ImGui::Button("Assets")) {
            NavigateToDirectory(rootPath_);
        }

        if (currentPath_ == rootPath_) return;

        // どちらのアセットルート配下か判定
        std::filesystem::path baseRoot;
        std::string rootLabel;
        if (currentPath_ == appAssetsPath_ ||
            (!std::filesystem::relative(currentPath_, appAssetsPath_).empty() &&
             std::filesystem::relative(currentPath_, appAssetsPath_).native()[0] != '.')) {
            baseRoot  = appAssetsPath_;
            rootLabel = "Application";
        } else {
            baseRoot  = engineAssetsPath_;
            rootLabel = "Engine";
        }

        UI::SameLine(); ImGui::Text(">"); UI::SameLine();
        if (ImGui::Button(rootLabel.c_str())) {
            NavigateToDirectory(baseRoot);
        }

        if (currentPath_ == baseRoot) return;

        // baseRoot 以降の各要素をボタン表示
        auto relativePath = std::filesystem::relative(currentPath_, baseRoot);
        std::filesystem::path currentDir = baseRoot;
        for (const auto& part : relativePath) {
            UI::SameLine(); ImGui::Text(">"); UI::SameLine();
            currentDir /= part;
            std::string buttonLabel = part.string();
            if (ImGui::Button(buttonLabel.c_str())) {
                NavigateToDirectory(currentDir);
            }
        }
    }

    std::filesystem::path ProjectView::GetCurrentFolder() const
    {
        if (currentPath_ == rootPath_) {
            return {};
        }
        return ProjectPaths::MakeRelative(currentPath_);
    }

    void ProjectView::OpenFolder(const std::filesystem::path& relativeFolder)
    {
        if (relativeFolder.empty() || relativeFolder.is_absolute()) {
            return;
        }
        const std::filesystem::path relative = relativeFolder.lexically_normal();
        if (!relative.empty() && *relative.begin() == "..") {
            return;
        }
        const std::filesystem::path folder =
            ProjectPaths::Resolve(Logger::GetInstance().PathToUtf8(relative)).lexically_normal();
        if (!IsWithin(folder, appAssetsPath_) && !IsWithin(folder, engineAssetsPath_)) {
            return;
        }
        std::error_code error;
        if (std::filesystem::is_directory(folder, error)) {
            NavigateToDirectory(folder);
        }
    }

    bool ProjectView::IsSelected(const std::filesystem::path& path) const
    {
        return std::find(selection_.begin(), selection_.end(), path) != selection_.end();
    }

    std::vector<std::filesystem::path> ProjectView::SelectedPaths() const
    {
        return selection_;
    }

    void ProjectView::UpdateSelection(const Entry& entry, int index)
    {
        const ImGuiIO& io = ImGui::GetIO();

        if (io.KeyShift && selectionAnchor_ >= 0 && !shownEntries_.empty()) {
            // 起点から今の行までをまとめて選ぶ
            const int last = static_cast<int>(shownEntries_.size()) - 1;
            const int from = (std::min)((std::max)(selectionAnchor_, 0), last);
            const int to = (std::min)((std::max)(index, 0), last);
            selection_.clear();
            for (int i = (std::min)(from, to); i <= (std::max)(from, to); ++i) {
                selection_.push_back(shownEntries_[static_cast<std::size_t>(i)].path);
            }
        } else if (io.KeyCtrl) {
            // 足し引き
            const auto found = std::find(selection_.begin(), selection_.end(), entry.path);
            if (found != selection_.end()) {
                selection_.erase(found);
            } else {
                selection_.push_back(entry.path);
            }
            selectionAnchor_ = index;
        } else {
            selection_.assign(1, entry.path);
            selectionAnchor_ = index;
        }

        // インスペクタに出すのは最後に触った 1 件。選択から外したときは残りの末尾を出す
        selectedPath_ = IsSelected(entry.path) ? entry.path
            : (selection_.empty() ? std::filesystem::path{} : selection_.back());
        ++selectionClickCount_;
    }

    void ProjectView::OpenNewFolderDialog(const std::filesystem::path& parent)
    {
        showNewFolderDialog_ = true;
        newFolderParent_ = parent;
        newFolderError_.clear();
        newFolderName_[0] = '\0';
    }

    void ProjectView::DrawNewFolderDialog()
    {
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = "新しいフォルダ", .width = 420.0f, .commitLabel = "作成",
                              .show = &showNewFolderDialog_, .error = &newFolderError_ },
            [this] {
                ImGui::Text("%s の中に作ります", GetRelativePath(newFolderParent_).c_str());
                UI::Separator();

                return UI::InputText("名前", newFolderName_, sizeof(newFolderName_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
            },
            [this, &created] {
                return Editor::AssetFileOperations::CreateFolder(newFolderParent_, newFolderName_,
                    &created, &newFolderError_);
            },
            [this, &created] {
                // 作った場所を開いて、新しいフォルダを選んだ状態にする
                selection_.assign(1, created);
                selectedPath_ = created;
                hasSubdirCache_.clear();
                treeDirCache_.clear();
                if (newFolderParent_ == currentPath_) {
                    currentEntries_ = GetCurrentDirectoryContents();
                } else {
                    NavigateToDirectory(newFolderParent_);
                }
            });
    }

    void ProjectView::DrawEntryContextMenu(const Entry& entry)
    {
        if (!ImGui::BeginPopupContextItem("##entryMenu")) {
            return;
        }

        // 選んでいないものを右クリックしたら、それだけを選び直す
        // （選んでいるものの上で開いたときは、選択をそのまま対象にする）
        if (!IsSelected(entry.path)) {
            selection_.assign(1, entry.path);
            selectedPath_ = entry.path;
        }

        const std::vector<std::filesystem::path> targets = SelectedPaths();
        const bool single = targets.size() == 1;
        if (single) {
            ImGui::TextDisabled("%s", entry.name.c_str());
        } else {
            ImGui::TextDisabled("%zu 件を選択中", targets.size());
        }
        ImGui::Separator();

        // Assets の一番上のフォルダは、切り取り・名前の変更・削除の対象にしない
        std::string changeError;
        const bool changeable = CanChangeAll(targets, &changeError);
        const bool canPaste = !clipboardPaths_.empty() && currentPath_ != rootPath_;

        if (ImGui::MenuItem("コピー", "Ctrl+C")) {
            clipboardPaths_ = targets;
            clipboardIsCut_ = false;
        }
        if (ImGui::MenuItem("切り取り", "Ctrl+X", false, changeable)) {
            clipboardPaths_ = targets;
            clipboardIsCut_ = true;
        }
        ExplainDisabled(changeable, changeError);
        if (ImGui::MenuItem("貼り付け", "Ctrl+V", false, canPaste)) {
            PasteIntoCurrentFolder();
        }
        ImGui::Separator();
        const bool renamable = single && changeable;
        if (ImGui::MenuItem("名前を変更", "F2", false, renamable)) {
            OpenRenameDialog(targets.front());
        }
        ExplainDisabled(renamable, single ? changeError : std::string("名前を変えられるのは 1 件だけです"));
        if (ImGui::MenuItem("削除", "Delete", false, changeable)) {
            OpenDeleteDialog(targets);
        }
        ExplainDisabled(changeable, changeError);
        ImGui::Separator();
        if (ImGui::MenuItem("エクスプローラで開く")) {
            const std::wstring folder = entry.isDirectory
                ? entry.path.wstring() : entry.path.parent_path().wstring();
            ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }

        ImGui::EndPopup();
    }

    void ProjectView::DrawFolderContextMenu(const std::filesystem::path& folder)
    {
        if (!ImGui::BeginPopupContextItem()) {
            return;
        }

        std::string changeError;
        const bool changeable = Editor::AssetFileOperations::CanChange(folder, &changeError);

        const std::string label = folder == appAssetsPath_ ? std::string("Application")
            : folder == engineAssetsPath_ ? std::string("Engine")
            : Logger::GetInstance().PathToUtf8(folder.filename());
        ImGui::TextDisabled("%s", label.c_str());
        ImGui::Separator();

        if (ImGui::MenuItem("フォルダを作成...")) {
            OpenNewFolderDialog(folder);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("名前を変更", nullptr, false, changeable)) {
            OpenRenameDialog(folder);
        }
        ExplainDisabled(changeable, changeError);
        if (ImGui::MenuItem("削除", nullptr, false, changeable)) {
            OpenDeleteDialog({ folder });
        }
        ExplainDisabled(changeable, changeError);
        ImGui::Separator();
        if (ImGui::MenuItem("エクスプローラで開く")) {
            ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }

        ImGui::EndPopup();
    }

    void ProjectView::HandleFileShortcuts()
    {
        // Project の窓にフォーカスがあるときだけ効かせる（他の窓の Ctrl+C を奪わない）
        if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
            return;
        }
        if (showRenameDialog_ || showDeleteDialog_ || showNewScriptDialog_ || showNewFolderDialog_
            || showNewMaterialDialog_ || showNewShaderGraphDialog_ || showNewAnimatorDialog_) {
            return;
        }

        const bool ctrl = ImGui::GetIO().KeyCtrl;
        const std::vector<std::filesystem::path> targets = SelectedPaths();

        // 切り取り・名前の変更・削除は、対象にできないものが混ざっていたら訳をログへ出して止める
        const auto changeable = [&targets] {
            std::string reason;
            if (CanChangeAll(targets, &reason)) {
                return true;
            }
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System, "{}", reason);
            return false;
            };

        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_C) && !targets.empty()) {
            clipboardPaths_ = targets;
            clipboardIsCut_ = false;
        }
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_X) && !targets.empty() && changeable()) {
            clipboardPaths_ = targets;
            clipboardIsCut_ = true;
        }
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_V) && !clipboardPaths_.empty()) {
            PasteIntoCurrentFolder();
        }
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_A) && !shownEntries_.empty()) {
            selection_.clear();
            for (const Entry& shown : shownEntries_) {
                selection_.push_back(shown.path);
            }
            selectedPath_ = selection_.back();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F2) && targets.size() == 1 && changeable()) {
            OpenRenameDialog(targets.front());
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !targets.empty() && changeable()) {
            OpenDeleteDialog(targets);
        }
    }

    void ProjectView::PasteIntoCurrentFolder()
    {
        if (clipboardPaths_.empty()) {
            return;
        }

        std::vector<std::filesystem::path> pasted;
        std::string lastError;
        int failed = 0;
        for (const std::filesystem::path& source : clipboardPaths_) {
            std::filesystem::path result;
            std::string error;
            const bool ok = clipboardIsCut_
                ? Editor::AssetFileOperations::Move(source, currentPath_, &result, &error)
                : Editor::AssetFileOperations::Copy(source, currentPath_, &result, &error);
            if (ok) {
                pasted.push_back(result);
            } else {
                ++failed;
                lastError = error;
            }
        }

        if (clipboardIsCut_) {
            clipboardPaths_.clear();  // 切り取りは 1 回だけ
        }
        if (!pasted.empty()) {
            selection_ = pasted;
            selectedPath_ = pasted.back();
            currentEntries_ = GetCurrentDirectoryContents();
        }
        if (failed > 0) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "貼り付けできないものが {} 件ありました: {}", failed, lastError);
        }
    }

    void ProjectView::OpenRenameDialog(const std::filesystem::path& target)
    {
        showRenameDialog_ = true;
        renameTarget_ = target;
        renameError_.clear();

        CopyToBuffer(renameBuffer_, Logger::GetInstance().PathToUtf8(target.filename()));
    }

    void ProjectView::DrawRenameDialog()
    {
        std::filesystem::path result;
        UI::DrawModalDialog({ .title = "名前を変更", .width = 420.0f, .commitLabel = "変更",
                              .show = &showRenameDialog_, .error = &renameError_ },
            [this] {
                UI::Hint("実物のファイルの名前が変わります。GUID を持つ .meta も一緒に付いていきます。");
                if (renameTarget_.extension() == ".as") {
                    UI::Hint("スクリプトはクラス名とファイル名を合わせてください（中のクラス名は変わりません）。");
                }
                UI::Separator();

                return UI::InputText("新しい名前", renameBuffer_, sizeof(renameBuffer_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
            },
            [this, &result] {
                return Editor::AssetFileOperations::Rename(renameTarget_, renameBuffer_, &result, &renameError_);
            },
            [this, &result] {
                // 開いているフォルダかその親の名前を変えたら、新しい名前の側を開き直す
                FollowRenamedFolder(renameTarget_, result);
                selection_.assign(1, result);
                selectedPath_ = result;
                hasSubdirCache_.clear();
                treeDirCache_.clear();
                currentEntries_ = GetCurrentDirectoryContents();
            });
    }

    void ProjectView::OpenDeleteDialog(std::vector<std::filesystem::path> targets)
    {
        if (targets.empty()) {
            return;
        }
        showDeleteDialog_ = true;
        deleteTargets_ = std::move(targets);
        deleteError_.clear();

        // 窓に出す注意（フォルダの中のファイルの数・エンジンのアセットか）を開いたときに数えておく
        deleteHasFolder_ = false;
        deleteFileCount_ = 0;
        deleteHasEngineAsset_ = false;
        for (const std::filesystem::path& target : deleteTargets_) {
            deleteHasEngineAsset_ = deleteHasEngineAsset_ || Editor::AssetFileOperations::IsEngineAsset(target);

            std::error_code ec;
            if (!std::filesystem::is_directory(target, ec)) {
                continue;
            }
            deleteHasFolder_ = true;
            auto it = std::filesystem::recursive_directory_iterator(target,
                std::filesystem::directory_options::skip_permission_denied, ec);
            for (const auto end = std::filesystem::recursive_directory_iterator(); !ec && it != end; it.increment(ec)) {
                std::error_code fileEc;
                if (it->is_regular_file(fileEc) && it->path().extension() != ".meta") {
                    ++deleteFileCount_;
                }
            }
        }
    }

    void ProjectView::DrawDeleteDialog()
    {
        UI::DrawModalDialog({ .title = "削除", .width = 460.0f, .commitLabel = "ごみ箱へ移す",
                              .show = &showDeleteDialog_, .error = &deleteError_ },
            [this] {
                Logger& logger = Logger::GetInstance();

                if (deleteTargets_.size() == 1) {
                    ImGui::Text("%s を削除しますか？",
                        logger.PathToUtf8(deleteTargets_.front().filename()).c_str());
                } else {
                    ImGui::Text("%zu 件を削除しますか？", deleteTargets_.size());
                    // 多いときは頭だけ出す（窓が縦に伸び続けないように）
                    constexpr std::size_t kShowAtMost = 8;
                    for (std::size_t i = 0; i < deleteTargets_.size() && i < kShowAtMost; ++i) {
                        ImGui::BulletText("%s", logger.PathToUtf8(deleteTargets_[i].filename()).c_str());
                    }
                    if (deleteTargets_.size() > kShowAtMost) {
                        ImGui::BulletText("ほか %zu 件", deleteTargets_.size() - kShowAtMost);
                    }
                }
                if (deleteHasFolder_) {
                    if (deleteFileCount_ > 0) {
                        ImGui::TextColored(Theme::kError, "フォルダの中のファイル %zu 個もまとめて消えます。", deleteFileCount_);
                    } else {
                        ImGui::TextColored(Theme::kError, "フォルダの中身もまとめて消えます。");
                    }
                }
                if (deleteHasEngineAsset_) {
                    ImGui::TextColored(Theme::kWarn, "エンジンのアセットです。このエンジンを使うどのプロジェクトからも消えます。");
                }
                UI::Hint("ごみ箱へ送るので、間違えたらエクスプローラのごみ箱から戻せます。");
                return false;
            },
            [this] {
                std::vector<std::filesystem::path> left;
                std::string lastError;
                for (const std::filesystem::path& target : deleteTargets_) {
                    std::string error;
                    if (Editor::AssetFileOperations::MoveToRecycleBin(target, &error)) {
                        std::erase(selection_, target);
                        std::erase(clipboardPaths_, target);
                        if (selectedPath_ == target) { selectedPath_.clear(); }
                    } else {
                        left.push_back(target);
                        lastError = error;
                    }
                }
                // 開いていたフォルダごと消したときは、残っている親へ移る
                LeaveMissingFolder();
                hasSubdirCache_.clear();
                treeDirCache_.clear();
                currentEntries_ = GetCurrentDirectoryContents();
                if (left.empty()) {
                    return true;
                }
                // 消せなかったものだけ残して、訳を出したまま開いておく
                deleteTargets_ = std::move(left);
                deleteError_ = lastError;
                return false;
            });
    }

    void ProjectView::DrawCreateContextMenu()
    {
        // 項目の上の右クリックは項目のメニューに任せ、空きを右クリックしたときだけ開く
        if (!entryHoveredThisFrame_ && !ImGui::IsAnyItemHovered()
            && ImGui::IsMouseReleased(ImGuiMouseButton_Right)
            && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup)) {
            ImGui::OpenPopup("##projectCreate");
        }
        if (!ImGui::BeginPopup("##projectCreate")) {
            return;
        }

        // 仮想ルート（Application と Engine を並べた所）では、スクリプト以外の作成と貼り付けを止める
        const bool atRoot = currentPath_ == rootPath_;
        const std::string rootReason = "Application か Engine のフォルダを開いてから作ってください";

        if (ImGui::MenuItem("フォルダを作成...", nullptr, false, !atRoot)) {
            OpenNewFolderDialog(currentPath_);
        }
        ExplainDisabled(!atRoot, rootReason);
        if (ImGui::MenuItem("スクリプトを作成...")) {
            OpenNewScriptDialog();
        }
        if (ImGui::MenuItem("マテリアルを作成...", nullptr, false, !atRoot)) {
            OpenNewMaterialDialog();
        }
        ExplainDisabled(!atRoot, rootReason);
        if (ImGui::MenuItem("シェーダーグラフを作成...", nullptr, false, !atRoot)) {
            OpenNewShaderGraphDialog(false);
        }
        ExplainDisabled(!atRoot, rootReason);
        if (ImGui::MenuItem("シェーダーサブグラフを作成...", nullptr, false, !atRoot)) {
            OpenNewShaderGraphDialog(true);
        }
        ExplainDisabled(!atRoot, rootReason);
        if (ImGui::MenuItem("アニメーター設定を作成...", nullptr, false, !atRoot)) {
            OpenNewAnimatorDialog();
        }
        ExplainDisabled(!atRoot, rootReason);
        if (ImGui::MenuItem("エフェクトを作成...", nullptr, false, !atRoot)) {
            OpenNewEffectDialog();
        }
        ExplainDisabled(!atRoot, rootReason);
        if (ImGui::MenuItem("デカールを作成...", nullptr, false, !atRoot)) {
            OpenNewDecalDialog();
        }
        ExplainDisabled(!atRoot, rootReason);
        ImGui::Separator();
        const bool canPaste = !clipboardPaths_.empty() && !atRoot;
        if (ImGui::MenuItem("貼り付け", "Ctrl+V", false, canPaste)) {
            PasteIntoCurrentFolder();
        }
        ExplainDisabled(canPaste || clipboardPaths_.empty(), rootReason);
        ImGui::EndPopup();
    }

    void ProjectView::OpenNewScriptDialog()
    {
        showNewScriptDialog_ = true;
        newScriptError_.clear();
        newScriptName_[0] = '\0';

        // 置き先は今開いているフォルダ。スクリプトのフォルダの外にいるならその根を出す
        const std::filesystem::path scriptRoot = Editor::ScriptTemplate::GetScriptRoot();
        std::filesystem::path folder = GetCurrentFolder().lexically_normal();
        const std::filesystem::path fromRoot = folder.lexically_relative(scriptRoot);
        if (fromRoot.empty() || *fromRoot.begin() == "..") {
            folder = scriptRoot;
        }
        CopyToBuffer(newScriptFolder_, folder.generic_string());

        if (newScriptTemplate_.empty()) {
            const std::vector<Editor::ScriptTemplate::Entry> templates = Editor::ScriptTemplate::List();
            newScriptTemplate_ = templates.empty() ? std::string("Basic") : templates.front().id;
            for (const auto& entry : templates) {
                if (entry.id == "Basic") { newScriptTemplate_ = entry.id; break; }
            }
        }
    }

    void ProjectView::DrawNewScriptDialog()
    {
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = "新しいスクリプト", .width = 460.0f, .commitLabel = "作成",
                              .show = &showNewScriptDialog_, .error = &newScriptError_ },
            [this] {
                UI::Hint("クラス名がそのままファイル名とコンポーネントの型名になります。");
                UI::Separator();

                UI::InputText("置き先", newScriptFolder_, sizeof(newScriptFolder_));
                UI::InputText("クラス名", newScriptName_, sizeof(newScriptName_));

                const std::vector<Editor::ScriptTemplate::Entry> templates = Editor::ScriptTemplate::List();
                if (templates.empty()) {
                    UI::Hint("雛形が見つかりません（Engine/Templates/Scripts）。中身の無いクラスを作ります。");
                } else {
                    ImGui::TextUnformatted("雛形");
                    for (const auto& entry : templates) {
                        ImGui::PushID(entry.id.c_str());
                        if (ImGui::RadioButton(entry.label.c_str(), newScriptTemplate_ == entry.id)) {
                            newScriptTemplate_ = entry.id;
                        }
                        ImGui::PopID();
                    }
                }

                ImGui::Checkbox("作ったら VS Code で開く", &openNewScriptAfterCreate_);
                return false;
            },
            [this, &created] {
                return Editor::ScriptTemplate::Create(std::filesystem::path(newScriptFolder_),
                    newScriptName_, newScriptTemplate_, &created, &newScriptError_);
            },
            [this, &created] {
                // 作った場所を開いて、そのファイルを選んでおく
                NavigateToDirectory(created.parent_path());
                selection_.assign(1, created);
                selectedPath_ = created;
                if (openNewScriptAfterCreate_) {
                    Editor::OpenInCodeEditor(created);
                }
            });
    }

    void ProjectView::OpenNewMaterialDialog()
    {
        showNewMaterialDialog_ = true;
        newMaterialError_.clear();
        newMaterialName_[0] = '\0';
    }

    void ProjectView::DrawNewMaterialDialog()
    {
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = "新しいマテリアル", .width = 460.0f, .commitLabel = "作成",
                              .show = &showNewMaterialDialog_, .error = &newMaterialError_ },
            [this] {
                UI::Hint("今開いているフォルダへ、マテリアル（.mat）を作ります。付ける先は後から変えられません。");
                UI::Separator();

                if (ImGui::RadioButton("スプライト／UI 画像", !newMaterialForModel_)) {
                    newMaterialForModel_ = false;
                }
                UI::SameLine();
                if (ImGui::RadioButton("3D モデル", newMaterialForModel_)) {
                    newMaterialForModel_ = true;
                }

                if (ImGui::IsWindowAppearing()) {
                    ImGui::SetKeyboardFocusHere();
                }
                const bool enterPressed = UI::InputText("名前", newMaterialName_, sizeof(newMaterialName_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::Checkbox(newMaterialForModel_ ? "シェーダの雛形も作る（名前.Surface.hlsl）"
                                                     : "ピクセルシェーダの雛形も作る（名前.PS.hlsl）",
                    &newMaterialWithShader_);
                return enterPressed;
            },
            [this, &created] {
                const auto target = newMaterialForModel_ ? Editor::ShaderMaterialInspector::MaterialTarget::Model
                                                         : Editor::ShaderMaterialInspector::MaterialTarget::Sprite;
                return Editor::ShaderMaterialInspector::Create(GetCurrentFolder(), newMaterialName_,
                    target, newMaterialWithShader_, &created, &newMaterialError_);
            },
            [this, &created] {
                NavigateToDirectory(created.parent_path());
                selection_.assign(1, created);
                selectedPath_ = created;
            });
    }

    void ProjectView::OpenNewShaderGraphDialog(bool subGraph)
    {
        showNewShaderGraphDialog_ = true;
        newShaderGraphSubGraph_ = subGraph;
        newShaderGraphError_.clear();
        newShaderGraphName_[0] = '\0';
        newShaderGraphTarget_ = static_cast<int>(Editor::ShaderGraph::Target::Sprite);
    }

    void ProjectView::DrawNewShaderGraphDialog()
    {
        const bool subGraph = newShaderGraphSubGraph_;
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = subGraph ? "新しいシェーダーサブグラフ###NewShaderGraph" : "新しいシェーダーグラフ###NewShaderGraph",
                              .width = 480.0f, .commitLabel = "作成",
                              .show = &showNewShaderGraphDialog_, .error = &newShaderGraphError_ },
            [this, subGraph] {
                if (subGraph) {
                    UI::Hint("今開いているフォルダへ、サブグラフ（名前.shadersubgraph）を作ります。シェーダと .mat は作りません。");
                    UI::Hint("グラフの検索の Sub Graphs から置くか、シェーダーグラフの窓へドラッグして使います。");
                    UI::Hint("下で選ぶのはサブグラフの窓のプレビューの目標です。後から変えられます。");
                } else {
                    UI::Hint("今開いているフォルダへ、グラフ（名前.shadergraph）と、グラフが作るシェーダ、");
                    UI::Hint("それを使うマテリアル（名前.mat）を作ります。目標は後から変えられません（3D の Lit と Unlit の間だけは変えられます）。");
                }
                UI::Separator();

                for (const Editor::ShaderGraph::Target target : Editor::ShaderGraph::kAllTargetList) {
                    if (target != Editor::ShaderGraph::kAllTargetList[0]) {
                        UI::SameLine();
                    }
                    if (ImGui::RadioButton(Editor::ShaderGraph::DisplayName(target), newShaderGraphTarget_ == static_cast<int>(target))) {
                        newShaderGraphTarget_ = static_cast<int>(target);
                    }
                }
                const auto newTarget = static_cast<Editor::ShaderGraph::Target>(newShaderGraphTarget_);
                if (subGraph) {
                    UI::Hint("使える目標は中のノードで決まります。");
                } else if (newTarget == Editor::ShaderGraph::Target::PostEffect) {
                    UI::Hint("シェーダは 名前.Graph.CS.hlsl。グラフの Inspector から Project.json の postEffects へ足すと画面に掛かります。");
                } else if (Editor::ShaderGraph::Is3D(newTarget)) {
                    UI::Hint("シェーダは 名前.Graph.Surface.hlsl。MeshRenderer のマテリアルに .mat を付けて使います。");
                } else if (newTarget == Editor::ShaderGraph::Target::Particle) {
                    UI::Hint("シェーダは 名前.Graph.Particle.hlsl。VFX エディタの放出元の描き方の材質に .mat を付けて使います。");
                } else {
                    UI::Hint("シェーダは 名前.Graph.PS.hlsl。スプライトと UI 画像に .mat を付けて使います。");
                }
                UI::Separator();

                if (ImGui::IsWindowAppearing()) {
                    ImGui::SetKeyboardFocusHere();
                }
                return UI::InputText("名前", newShaderGraphName_, sizeof(newShaderGraphName_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
            },
            [this, subGraph, &created] {
                const auto target = static_cast<Editor::ShaderGraph::Target>(newShaderGraphTarget_);
                return subGraph
                    ? Editor::ShaderGraph::CreateSubGraph(GetCurrentFolder(), newShaderGraphName_, target, &created, &newShaderGraphError_)
                    : Editor::ShaderGraph::CreateGraph(GetCurrentFolder(), newShaderGraphName_, target, &created, &newShaderGraphError_);
            },
            [this, &created] {
                NavigateToDirectory(created.parent_path());
                selection_.assign(1, created);
                selectedPath_ = created;
                Editor::ShaderGraph::ShaderGraphEditor::Get().Open(created);
            });
    }

    void ProjectView::OpenNewAnimatorDialog()
    {
        showNewAnimatorDialog_ = true;
        newAnimatorError_.clear();
        newAnimatorName_[0] = '\0';
    }

    void ProjectView::DrawNewAnimatorDialog()
    {
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = "新しいアニメーター設定", .width = 460.0f, .commitLabel = "作成",
                              .show = &showNewAnimatorDialog_, .error = &newAnimatorError_ },
            [this] {
                UI::Hint("今開いているフォルダへ、アニメーター設定（名前.animator）を作ります。");
                UI::Hint("状態・遷移・パラメータはアニメーターの窓で組みます。");
                UI::Separator();
                if (ImGui::IsWindowAppearing()) {
                    ImGui::SetKeyboardFocusHere();
                }
                return UI::InputText("名前", newAnimatorName_, sizeof(newAnimatorName_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
            },
            [this, &created] {
                return Editor::AnimatorEditor::CreateControllerFile(GetCurrentFolder(), newAnimatorName_,
                    &created, &newAnimatorError_);
            },
            [this, &created] {
                NavigateToDirectory(created.parent_path());
                selection_.assign(1, created);
                selectedPath_ = created;
                Editor::AnimatorEditor::Get().Open(created);
            });
    }

    void ProjectView::OpenNewEffectDialog()
    {
        showNewEffectDialog_ = true;
        newEffectError_.clear();
        newEffectName_[0] = '\0';
    }

    void ProjectView::DrawNewEffectDialog()
    {
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = "新しいエフェクト", .width = 460.0f, .commitLabel = "作成",
                              .show = &showNewEffectDialog_, .error = &newEffectError_ },
            [this] {
                UI::Hint("今開いているフォルダへ、エフェクト（名前.vfx）を作ります。");
                UI::Hint("放出元・時間・モジュールは VFX エディタで組みます。");
                UI::Separator();
                if (ImGui::IsWindowAppearing()) {
                    ImGui::SetKeyboardFocusHere();
                }
                return UI::InputText("名前", newEffectName_, sizeof(newEffectName_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
            },
            [this, &created] {
                return Editor::VfxEditor::CreateEffectFile(GetCurrentFolder(), newEffectName_,
                    &created, &newEffectError_);
            },
            [this, &created] {
                NavigateToDirectory(created.parent_path());
                selection_.assign(1, created);
                selectedPath_ = created;
                Editor::VfxEditor::Get().Open(created);
            });
    }

    void ProjectView::OpenNewDecalDialog()
    {
        showNewDecalDialog_ = true;
        newDecalError_.clear();
        newDecalName_[0] = '\0';
    }

    void ProjectView::DrawNewDecalDialog()
    {
        std::filesystem::path created;
        UI::DrawModalDialog({ .title = "新しいデカール", .width = 460.0f, .commitLabel = "作成",
                              .show = &showNewDecalDialog_, .error = &newDecalError_ },
            [this] {
                UI::Hint("今開いているフォルダへ、面に貼る汚れ・ひび・ポスターなどの見た目（名前.decal）を作ります。");
                UI::Hint("画像と混ぜ方は、作ったファイルを選ぶと下のインスペクタで決められます。");
                UI::Separator();
                if (ImGui::IsWindowAppearing()) {
                    ImGui::SetKeyboardFocusHere();
                }
                return UI::InputText("名前", newDecalName_, sizeof(newDecalName_),
                    ImGuiInputTextFlags_EnterReturnsTrue);
            },
            [this, &created] {
                return Editor::DecalAssetInspector::Create(GetCurrentFolder(), newDecalName_, &created, &newDecalError_);
            },
            [this, &created] {
                NavigateToDirectory(created.parent_path());
                selection_.assign(1, created);
                selectedPath_ = created;
            });
    }

    void ProjectView::OpenFile(const std::filesystem::path& filePath)
    {
        if (!std::filesystem::exists(filePath)) {
            return;
        }

        // エフェクトは VFX エディタで開く
        if (ClassifyKind(filePath, false) == Kind::VisualEffect) {
            Editor::VfxEditor::Get().Open(filePath);
            return;
        }

        // アニメーター設定はアニメーターの窓で開く
        if (ClassifyKind(filePath, false) == Kind::Animator) {
            Editor::AnimatorEditor::Get().Open(filePath);
            return;
        }

        // シェーダーグラフはエディタのシェーダーグラフの窓で開く
        if (ClassifyKind(filePath, false) == Kind::ShaderGraph) {
            Editor::ShaderGraph::ShaderGraphEditor::Get().Open(filePath);
            return;
        }

        // プレハブはエディタのプレハブモードで開く
        if (ClassifyKind(filePath, false) == Kind::Prefab) {
            const std::string guid = AssetDatabase::GetInstance().GetGUID(filePath);
            const AssetInfo* const info = guid.empty() ? nullptr : AssetDatabase::GetInstance().FindAssetByGUID(guid);
            SceneDebugEditor* const editor = Editor::SceneAccess::SceneEditor();
            if (info && editor) {
                editor->OpenPrefabMode(*info);
            }
            return;
        }

        HINSTANCE result = ::ShellExecuteW(nullptr, L"open", filePath.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) {
            Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::System, "{}", "Failed to open file: " + filePath.string());
        }
    }

    std::string ProjectView::GetRelativePath(const std::filesystem::path& fullPath)
    {
        std::string result = "Assets";

        // ルートパスと同じ場合は "Assets" のみ
        if (fullPath == rootPath_) {
            return result;
        }

        // 綴り（Application/… か Engine/…）を取得
        const std::filesystem::path relativePath = ProjectPaths::MakeRelative(fullPath);

        // パスの各要素を " > " で連結
        for (const auto& part : relativePath) {
            result += " > " + Logger::GetInstance().PathToUtf8(part);
        }

        return result;
    }

    ProjectView::PNGPreviewInfo ProjectView::GetPNGPreview(const std::filesystem::path& filePath)
    {
        PNGPreviewInfo result;
        result.width = iconSize_;
        result.height = iconSize_;
        
        std::string pathStr = filePath.string();
        
        // キャッシュに存在する場合はそれを返す
        auto it = pngPreviewInfoCache_.find(pathStr);
        if (it != pngPreviewInfoCache_.end()) {
            return it->second;
        }
        
        try {
            auto& textureManager = TextureManager::GetInstance();
            
            // 綴り（Application/… か Engine/…）に変換
            std::filesystem::path relativePath = ProjectPaths::MakeRelative(filePath);
            std::string relativePathStr = relativePath.generic_string();

            // テクスチャを読み込む
            auto texture = textureManager.Load(relativePathStr);

            if (texture.texture) {
                // メタデータを取得してアスペクト比を計算
                auto metadata = textureManager.GetMetadata(relativePathStr);
                float aspectRatio = static_cast<float>(metadata.width) / static_cast<float>(metadata.height);
                
                // アイコンサイズに収まるようにスケーリング
                if (aspectRatio > 1.0f) {
                    result.width = iconSize_;
                    result.height = iconSize_ / aspectRatio;
                } else {
                    result.width = iconSize_ * aspectRatio;
                    result.height = iconSize_;
                }
                
                result.gpuHandle = texture.gpuHandle;
                
                // キャッシュに保存
                pngPreviewCache_[pathStr] = texture.texture;
                pngPreviewInfoCache_[pathStr] = result;
            }
        }
        catch (const std::exception& e) {
            Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::System, "{}", "Failed to load PNG preview: " + std::string(e.what()));
        }
        
        return result;
    }
}
#endif // CORE_EDITOR


