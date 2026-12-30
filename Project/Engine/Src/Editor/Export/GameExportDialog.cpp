#include "pch.h"
#include "Editor/Export/GameExportDialog.h"

#ifdef CORE_EDITOR

#include "Editor/Export/ExportScope.h"
#include "Editor/ImGui/EditorTheme.h"

#include <imgui.h>

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <format>
#include <string>

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr const char* kTitle = "ゲームを書き出す";

        /// @brief 書き出さなかったものの一覧を、スクロールせずに見せる行の数
        constexpr size_t kUnusedListRows = 12;

        /// @brief path を表示用の UTF-8 にする
        std::string ToUtf8(const std::filesystem::path& path)
        {
            const std::u8string text = path.u8string();
            return std::string(text.begin(), text.end());
        }

        /// @brief ボタンの幅
        float ButtonWidth(const char* label)
        {
            return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        }

        /// @brief 見出しと値の 1 行
        void Row(const char* label, const std::string& value)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextColored(Theme::kTextMute, "%s", label);
            ImGui::TableSetColumnIndex(1);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(value.c_str());
            ImGui::PopTextWrapPos();
        }
    }

    void GameExportDialog::Open(bool sceneDirty)
    {
        if (state_ == State::Exporting) {
            return;
        }
        plan_ = GameExporter::Plan();
        scriptStrings_ = ExportScope::CollectScriptStrings();
        settingsSaveFailed_ = false;
        sceneDirty_ = sceneDirty;
        result_ = {};
        state_ = State::Ready;
        requestOpen_ = true;
    }

    void GameExportDialog::Draw()
    {
        if (state_ == State::Closed) {
            return;
        }
        if (requestOpen_) {
            ImGui::OpenPopup(kTitle);
            requestOpen_ = false;
        }

        // 書き出しが終わったら結果を受け取る
        if (state_ == State::Exporting && task_.valid() &&
            task_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            result_ = task_.get();
            state_ = State::Done;
        }

        const float fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(fontSize * 44.0f, 0.0f), ImVec2(fontSize * 44.0f, FLT_MAX));

        // 書き出している間は閉じさせない
        bool open = true;
        const bool visible = ImGui::BeginPopupModal(kTitle, state_ == State::Exporting ? nullptr : &open,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
        if (!visible) {
            if (!ImGui::IsPopupOpen(kTitle) && state_ != State::Exporting) {
                state_ = State::Closed;
            }
            return;
        }

        switch (state_) {
        case State::Ready:     DrawReady(); break;
        case State::Exporting: DrawExporting(); break;
        case State::Done:      DrawDone(); break;
        default: break;
        }
        if (state_ == State::Closed) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void GameExportDialog::DrawReady()
    {
        const float fontSize = ImGui::GetFontSize();
        if (ImGui::BeginTable("##Plan", 2)) {
            ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, fontSize * 7.0f);
            ImGui::TableSetupColumn("##Value", ImGuiTableColumnFlags_WidthStretch);
            Row("書き出す先", ToUtf8(plan_.destination));
            Row("Release の exe", plan_.error.empty()
                ? ToUtf8(plan_.releaseExe) + "（ビルド " + plan_.releaseBuiltAt + "）"
                : std::string("－"));
            Row("写すもの", "Release のフォルダの exe と Binaries（DLL）\nEngine\\Assets・Application\\Assets・Application\\Config\n"
                "（外したシーンと、そのシーンだけが使うモデル・テクスチャ・音は除きます）\n"
                "外部ライブラリのライセンスの表記を THIRD_PARTY_NOTICES.txt に書きます");
            Row("変換するもの", "画像のテクスチャ（PNG・JPG など）は写さず、DDS に変換して\nEngine\\Cooked・Application\\Cooked に書きます\n"
                "モデル（glTF・OBJ など）も写さず、.cmesh に変換して同じ場所に書きます\n"
                "シーン・プレハブ・マテリアル・設定などの JSON は、MessagePack（バイナリ）にして同じ名前で書きます\n"
                "シェーダは、エディタやゲームで一度でもコンパイルしたものを DXIL にして同じ場所に書きます");
            ImGui::EndTable();
        }
        ImGui::Spacing();
        DrawScenes();
        ImGui::Spacing();
        DrawDlss();
        ImGui::Spacing();

        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(Theme::kTextMute, "%s",
            "書き出す先の Engine\\Assets・Application\\Assets・Application\\Config・Engine\\Cooked・Application\\Cooked は、"
            "消してから書き直します。ゲームが書く Application\\Saved は残します。");
        if (sceneDirty_) {
            ImGui::TextColored(Theme::kWarn, "%s", "保存していない変更は書き出しに入りません。先にシーンを保存してください。");
        }
        if (!plan_.error.empty()) {
            ImGui::TextColored(Theme::kError, "%s", plan_.error.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::Spacing();

        const char* cancelLabel = "やめる";
        const char* exportLabel = "書き出す";
        AlignButtons(ButtonWidth(cancelLabel) + ButtonWidth(exportLabel) + ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::Button(cancelLabel)) {
            state_ = State::Closed;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!plan_.error.empty());
        ImGui::PushStyleColor(ImGuiCol_Button, Theme::kAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::kAccentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::kAccentMuted);
        if (ImGui::Button(exportLabel)) {
            progress_ = std::make_unique<ExportProgress>();
            task_ = std::async(std::launch::async, [plan = plan_, progress = progress_.get()]() {
                return GameExporter::Export(plan, *progress);
                });
            state_ = State::Exporting;
        }
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
    }

    void GameExportDialog::DrawDlss()
    {
        ImGui::BeginDisabled(!plan_.canIncludeDlss);
        bool isIncluded = plan_.includeDlss;
        if (ImGui::Checkbox("DLSS を入れて書き出す", &isIncluded)) {
            settingsSaveFailed_ = !GameExporter::SetIncludeDlss(plan_, isIncluded);
        }
        ImGui::EndDisabled();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(Theme::kTextMute, "%s", plan_.canIncludeDlss
            ? "入れないときは、超解像は FSR で動きます。入れると約 57MB 増え、起動画面に NVIDIA DLSS の表示が出ます。"
              "ゲームのクレジットにも NVIDIA DLSS を使っていることを書いてください。"
            : "Release の Binaries に DLSS の DLL が無いので入れられません。超解像は FSR で動きます。");
        ImGui::PopTextWrapPos();

        if (!plan_.includeDlss) {
            return;
        }
        ImGui::Indent();
        ImGui::BeginDisabled(!plan_.canIncludeRayReconstruction);
        bool includesRayReconstruction = plan_.includeRayReconstruction;
        if (ImGui::Checkbox("影と映り込みを DLSS に任せる DLL も入れる", &includesRayReconstruction)) {
            settingsSaveFailed_ = !GameExporter::SetIncludeRayReconstruction(plan_, includesRayReconstruction);
        }
        ImGui::EndDisabled();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(Theme::kTextMute, "%s", plan_.canIncludeRayReconstruction
            ? "入れると約 46MB 増えます。入れないときは、影と映り込みのざらつきはエンジンの処理で取ります。"
            : "Release の Binaries に DLL（nvngx_dlssd.dll）が無いので入れられません。");
        ImGui::PopTextWrapPos();
        ImGui::Unindent();
    }

    void GameExportDialog::DrawScenes()
    {
        ImGui::TextUnformatted("書き出すシーン");
        if (plan_.scenes.empty()) {
            ImGui::TextColored(Theme::kTextMute, "%s", "保存したシーンがありません");
            return;
        }
        const ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchSame;
        if (ImGui::BeginTable("##Scenes", 2, flags)) {
            for (const std::string& scene : plan_.scenes) {
                ImGui::TableNextColumn();
                const bool initial = scene == plan_.initialScene;
                bool included = std::ranges::find(plan_.excludedScenes, scene) == plan_.excludedScenes.end();
                const std::string label = initial ? scene + "（起動シーン）" : scene;
                ImGui::BeginDisabled(initial);
                if (ImGui::Checkbox(label.c_str(), &included)) {
                    std::vector<std::string> excluded = plan_.excludedScenes;
                    if (included) {
                        std::erase(excluded, scene);
                    } else {
                        excluded.push_back(scene);
                    }
                    settingsSaveFailed_ = !GameExporter::SetExcludedScenes(plan_, std::move(excluded));
                }
                ImGui::EndDisabled();
            }
            ImGui::EndTable();
        }

        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(Theme::kTextMute, "%s",
            "外したシーンと、そのシーンだけが使うモデル・テクスチャ・音は書き出しません。"
            "どのシーンも使わないアセットは、スクリプトが組み立てたパスで読むかもしれないので書き出します。");
        for (const std::string& scene : plan_.excludedScenes) {
            if (scriptStrings_.contains(scene)) {
                ImGui::TextColored(Theme::kWarn, "%s", std::format(
                    "スクリプトに \"{}\" と書いてあります。Scene::ChangeScene で開くシーンなら、書き出すシーンに入れてください。",
                    scene).c_str());
            }
        }
        if (settingsSaveFailed_) {
            ImGui::TextColored(Theme::kError, "%s", "プロジェクト設定（Project.json）を保存できませんでした");
        }
        ImGui::PopTextWrapPos();
    }

    void GameExportDialog::DrawExporting()
    {
        const int cookTotal = progress_ ? progress_->cookTotal.load() : 0;
        const int cooked = progress_ ? progress_->cooked.load() : 0;
        const int total = progress_ ? progress_->total.load() : 0;
        const int copied = progress_ ? progress_->copied.load() : 0;

        // 準備 → モデル・テクスチャ・シェーダの変換 → ファイルの写しの順に進む
        const char* label = "書き出す準備をしています…";
        int done = 0;
        int count = 0;
        if (cooked < cookTotal) {
            label = "モデル・テクスチャ・シェーダ・JSON を変換しています…";
            done = cooked;
            count = cookTotal;
        } else if (total > 0 && (cookTotal > 0 || copied > 0)) {
            label = "ファイルを写しています…";
            done = copied;
            count = total;
        }
        ImGui::TextUnformatted(label);
        const std::string overlay = std::format("{} / {}", done, count);
        ImGui::ProgressBar(count > 0 ? static_cast<float>(done) / static_cast<float>(count) : 0.0f,
            ImVec2(-FLT_MIN, 0.0f), overlay.c_str());
    }

    void GameExportDialog::DrawDone()
    {
        ImGui::PushTextWrapPos(0.0f);
        if (!result_.error.empty()) {
            ImGui::TextColored(Theme::kError, "%s", "書き出せませんでした");
            ImGui::TextUnformatted(result_.error.c_str());
            for (const std::string& failure : result_.failures) {
                ImGui::BulletText("%s", failure.c_str());
            }
        } else {
            const double megabytes = static_cast<double>(result_.bytes) / (1024.0 * 1024.0);
            ImGui::TextColored(Theme::kOk, "%s",
                std::format("書き出しました（ファイル {} 個・{:.1f} MB・DDS に変換したテクスチャ {} 枚"
                    "（中身が同じで 1 つにまとめた DDS {} 個）・"
                    ".cmesh に変換したモデル {} 個・コンパイルしたシェーダ {} 本・MessagePack にした JSON {} 個）",
                    result_.fileCount, megabytes, result_.cookedTextures, result_.mergedTextures, result_.cookedModels,
                    result_.cookedShaders, result_.convertedJson).c_str());
            if (result_.excludedScenes > 0) {
                ImGui::TextUnformatted(std::format("書き出さなかったもの: シーン {} 個と、そのシーンだけが使うモデル {} 個・"
                    "テクスチャ {} 枚・音 {} 個", result_.excludedScenes, result_.excludedModels,
                    result_.excludedTextures, result_.excludedAudio).c_str());
            }
            if (!result_.unusedAssets.empty()) {
                ImGui::TextUnformatted(std::format("どこからも使われないので書き出さなかったもの: モデル {} 個・テクスチャ {} 枚・音 {} 個"
                    "（スクリプトで名前を組み立てて読むものは Resources フォルダに置くと書き出します）",
                    result_.unusedModels, result_.unusedTextures, result_.unusedAudio).c_str());
                if (ImGui::TreeNode("書き出さなかったものの一覧")) {
                    const float rows = static_cast<float>(std::min<size_t>(result_.unusedAssets.size(), kUnusedListRows));
                    ImGui::BeginChild("##UnusedAssets", ImVec2(0.0f, rows * ImGui::GetTextLineHeightWithSpacing() +
                        ImGui::GetStyle().WindowPadding.y * 2.0f), ImGuiChildFlags_Borders);
                    for (const std::string& asset : result_.unusedAssets) {
                        ImGui::TextUnformatted(asset.c_str());
                    }
                    ImGui::EndChild();
                    ImGui::TreePop();
                }
            }
            if (result_.cookedShaders == 0) {
                ImGui::TextColored(Theme::kWarn, "%s",
                    "シェーダの一覧が空なので、シェーダは遊ぶ人の PC でコンパイルされます。"
                    "エディタでゲームを一度動かしてから書き出し直してください。");
            }
            if (!result_.warnings.empty()) {
                ImGui::TextColored(Theme::kWarn, "%s", "書き出したものを確かめて、次のことが見つかりました:");
                for (const std::string& warning : result_.warnings) {
                    ImGui::BulletText("%s", warning.c_str());
                }
            }
            ImGui::TextColored(Theme::kTextMute, "%s", ToUtf8(plan_.destination).c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::Spacing();

        const char* explorerLabel = "エクスプローラーで開く";
        const char* closeLabel = "閉じる";
        const bool succeeded = result_.error.empty();
        const float width = (succeeded ? ButtonWidth(explorerLabel) + ImGui::GetStyle().ItemSpacing.x : 0.0f) +
                            ButtonWidth(closeLabel);
        AlignButtons(width);
        if (succeeded) {
            if (ImGui::Button(explorerLabel)) {
                ::ShellExecuteW(nullptr, L"open", plan_.destination.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::SameLine();
        }
        if (ImGui::Button(closeLabel)) {
            state_ = State::Closed;
        }
    }

    void GameExportDialog::AlignButtons(float width)
    {
        const float available = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, available - width));
    }
}

#endif // CORE_EDITOR
