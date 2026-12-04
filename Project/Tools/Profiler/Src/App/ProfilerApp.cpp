#include "App/ProfilerApp.h"

#include "Capture/ReportWriter.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Platform/FileDialog.h"
#include "Text/TextFormat.h"
#include "View/DrawHelpers.h"

#include <imgui.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>

namespace CoreEngine::Profiler
{
    namespace
    {
        namespace Theme = CoreEngine::Editor::Theme;

        constexpr const char* kDiscardPopupId = "保存していない記録";

        /// @brief 受け取りの最中に、数える範囲のまとめと重いフレームを数え直す間隔（秒）
        constexpr double kLiveAnalysisInterval = 1.0;
        constexpr const char* kConnectPopupId = "つなぐ";

        /// @brief "アドレス:ポート" か "アドレス" を分ける。ポートが無いか読めなければ port はそのまま
        void ParseEndpoint(const std::string& text, std::string& address, int& port)
        {
            const size_t colon = text.rfind(':');
            if (colon == std::string::npos) {
                if (!text.empty()) {
                    address = text;
                }
                return;
            }
            if (colon > 0) {
                address = text.substr(0, colon);
            }
            const int parsed = std::atoi(text.c_str() + colon + 1);
            if (parsed > 0 && parsed <= 65535) {
                port = parsed;
            }
        }

        /// @brief 状態の言葉と印の色
        void StateLabel(SessionState state, bool saving, bool waitingForLaunch, const char*& label, ImVec4& color)
        {
            if (saving) {
                label = "保存しています…";
                color = Theme::kWarm;
                return;
            }
            switch (state) {
            case SessionState::Connecting: label = waitingForLaunch ? "起動を待っています…" : "つないでいます…"; color = Theme::kWarm; break;
            case SessionState::Live: label = "接続中"; color = Theme::kOk; break;
            case SessionState::Stopped: label = "止めた"; color = Theme::kTextDim; break;
            case SessionState::Loading: label = "読み込んでいます…"; color = Theme::kWarm; break;
            case SessionState::File: label = "ファイル"; color = Theme::kAccentHover; break;
            default: label = "記録なし"; color = Theme::kTextMute; break;
            }
        }

        /// @brief 文字の高さの真ん中に丸い印を描いて、その分だけ右へ進める
        void StatusDot(const ImVec4& color)
        {
            const float height = ImGui::GetFrameHeight();
            const float radius = ImGui::GetTextLineHeight() * 0.28f;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(pos.x + radius, pos.y + height * 0.5f), radius,
                ImGui::GetColorU32(color));
            ImGui::Dummy(ImVec2(radius * 2.0f, height));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        }

        /// @brief 「・」で区切った薄い文字を同じ行へ足す
        void DetailText(const std::string& text)
        {
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
            ImGui::TextUnformatted("　・　");
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopStyleColor();
        }

        float ButtonWidth(const char* label)
        {
            return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        }

        /// @brief exe の場所から上へ辿って、エンジンのドキュメント（Project/Engine/Docs/index.html）を探す。無ければ空
        std::filesystem::path FindDocumentation()
        {
            std::wstring modulePath(MAX_PATH, L'\0');
            for (;;) {
                const DWORD length = ::GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
                if (length == 0) {
                    return {};
                }
                if (length < modulePath.size()) {
                    modulePath.resize(length);
                    break;
                }
                modulePath.resize(modulePath.size() * 2);
            }
            std::error_code error;
            for (std::filesystem::path dir = std::filesystem::path(modulePath).parent_path(); !dir.empty(); dir = dir.parent_path()) {
                for (const std::filesystem::path& candidate : { dir / L"Engine" / L"Docs" / L"index.html",
                         dir / L"Project" / L"Engine" / L"Docs" / L"index.html" }) {
                    if (std::filesystem::is_regular_file(candidate, error)) {
                        return candidate;
                    }
                }
                if (dir == dir.root_path()) {
                    break;
                }
            }
            return {};
        }

        /// @brief 保存の窓に最初に入れる名前（相手の exe の名前と今の日時）
        std::wstring DefaultSaveName(const SessionSummary& summary, bool hasSummary)
        {
            std::string program = hasSummary ? summary.program : std::string();
            if (const size_t dot = program.rfind('.'); dot != std::string::npos) {
                program.resize(dot);
            }
            if (program.empty()) {
                program = "trace";
            }
            SYSTEMTIME time = {};
            ::GetLocalTime(&time);
            const std::string name = std::format("{}_{:04}{:02}{:02}_{:02}{:02}{:02}.tracy", program,
                time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
            return Text::ToWide(name);
        }
    }

    ProfilerApp::ProfilerApp(const std::vector<std::wstring>& arguments)
        : documentation_(FindDocumentation())
    {
        std::string openPath;
        const bool connectOnStart = ParseArguments(arguments, openPath);
        if (!openPath.empty()) {
            session_.Open(openPath);
        } else if (connectOnStart) {
            session_.Connect(connectAddress_, static_cast<uint16_t>(connectPort_));
        }
    }

    bool ProfilerApp::ParseArguments(const std::vector<std::wstring>& arguments, std::string& openPath)
    {
        bool connect = false;
        for (size_t i = 0; i < arguments.size(); ++i) {
            const std::wstring& argument = arguments[i];
            if (argument == L"--connect") {
                connect = true;
                if (i + 1 < arguments.size() && !arguments[i + 1].starts_with(L"--")) {
                    ParseEndpoint(Text::ToUtf8(arguments[++i]), connectAddress_, connectPort_);
                }
            } else if (argument == L"--open") {
                if (i + 1 < arguments.size()) {
                    openPath = Text::ToUtf8(arguments[++i]);
                }
            } else if (!argument.starts_with(L"--")) {
                openPath = Text::ToUtf8(argument);
            }
        }
        return connect;
    }

    void ProfilerApp::ApplyForwardedArguments(const std::vector<std::wstring>& arguments)
    {
        std::string openPath;
        const bool connect = ParseArguments(arguments, openPath);
        if (!openPath.empty()) {
            RequestOpen(openPath);
        } else if (connect && session_.State() == SessionState::Empty) {
            Request(PendingAction::Connect);
        }
    }

    std::wstring ProfilerApp::WindowTitle() const
    {
        std::wstring title = L"CoreEngine Profiler";
        if (session_.State() == SessionState::File && !session_.FilePath().empty()) {
            title += L" — " + Text::ToWide(Text::FileName(session_.FilePath()));
        } else if (hasSummary_ && !summary_.program.empty()) {
            title += L" — " + Text::ToWide(summary_.program);
        }
        return title;
    }

    void ProfilerApp::RequestQuit()
    {
        Request(PendingAction::Quit);
    }

    void ProfilerApp::RequestOpen(const std::string& path)
    {
        pendingPath_ = path;
        Request(PendingAction::OpenPath);
    }

    void ProfilerApp::Request(PendingAction action)
    {
        if ((session_.IsBusy() || compareView_.IsLoading()) && action != PendingAction::Quit) {
            return;
        }
        if (session_.HasUnsavedData()) {
            pending_ = action;
            openDiscardPopup_ = true;
            return;
        }
        Run(action);
    }

    void ProfilerApp::Run(PendingAction action)
    {
        switch (action) {
        case PendingAction::Connect:
        case PendingAction::WaitForLaunch:
            session_.Connect(connectAddress_, static_cast<uint16_t>(connectPort_));
            waitingForLaunch_ = action == PendingAction::WaitForLaunch;
            break;
        case PendingAction::OpenDialog:
            openDialogRequested_ = true;
            break;
        case PendingAction::OpenPath:
            session_.Open(pendingPath_);
            break;
        case PendingAction::Quit:
            quit_ = true;
            break;
        default:
            break;
        }
    }

    void ProfilerApp::AfterFrame(HWND owner)
    {
        if (openDialogRequested_) {
            openDialogRequested_ = false;
            if (const auto path = Platform::ShowOpenTraceDialog(owner); path && !compareView_.IsLoading()) {
                session_.Open(Text::ToUtf8(*path));
            }
        }
        if (openCompareRequested_) {
            openCompareRequested_ = false;
            if (const auto path = Platform::ShowOpenTraceDialog(owner, L"比べる記録を開く"); path && !session_.IsBusy()) {
                compareView_.Open(Text::ToUtf8(*path));
                RequestTab(ViewTab::Compare);
            }
        }
        if (reportRequested_) {
            reportRequested_ = false;
            std::string stem = RecordLabel();
            if (const size_t dot = stem.rfind('.'); dot != std::string::npos) {
                stem.resize(dot);
            }
            ExportMarkdown(owner, BuildReport(), Text::ToWide(stem + "_集計.md"), L"集計を書き出す", "集計");
        }
        if (compareReportRequested_) {
            compareReportRequested_ = false;
            std::string stem = compareView_.FileName();
            if (const size_t dot = stem.rfind('.'); dot != std::string::npos) {
                stem.resize(dot);
            }
            ExportMarkdown(owner, compareView_.Markdown(), Text::ToWide("比較_" + stem + ".md"), L"比べた結果を書き出す", "比べた結果");
        }
        if (saveDialogRequested_) {
            saveDialogRequested_ = false;
            if (const auto path = Platform::ShowSaveTraceDialog(owner, DefaultSaveName(summary_, hasSummary_))) {
                session_.Save(Text::ToUtf8(*path));
            }
        }
    }

    void ProfilerApp::ExportMarkdown(HWND owner, const std::string& text, const std::wstring& defaultName, const wchar_t* title, const char* what)
    {
        if (text.empty()) {
            return;
        }
        const auto path = Platform::ShowSaveReportDialog(owner, defaultName, title);
        if (!path) {
            return;
        }
        const std::string utf8 = Text::ToUtf8(*path);
        ImGui::SetClipboardText(text.c_str());
        if (WriteTextFile(utf8, text)) {
            session_.SetNotice(NoticeLevel::Info, std::format("{}を書き出しました（同じ文をクリップボードへも写しました）: {}", what, utf8));
        } else {
            session_.SetNotice(NoticeLevel::Error, std::format("{}を書けませんでした（クリップボードへは写しました）: {}", what, utf8));
        }
    }

    std::string ProfilerApp::RecordLabel() const
    {
        if (session_.State() == SessionState::File && !session_.FilePath().empty()) {
            return std::string(Text::FileName(session_.FilePath()));
        }
        return "受け取った記録";
    }

    std::string ProfilerApp::BuildReport() const
    {
        if (!analysisValid_) {
            return {};
        }
        ReportInput input;
        input.source = RecordLabel();
        input.info = &recordInfo_;
        input.rangeText = analysisRange_;
        input.summary = &analysis_.summary;
        input.plots = &plotSummary_;
        input.diagnosis = &diagnosis_;
        input.cpu = &statsView_.CpuRows();
        input.gpu = &statsView_.GpuRows();
        input.heavy = &analysis_.heavy;
        return WriteReportMarkdown(input);
    }

    void ProfilerApp::UpdateAnalysis(const tracy::Worker& worker, bool live, double now)
    {
        const bool changed = !analysisValid_ || analysisVersion_ != filter_.version || analysisFirst_ != filter_.first;
        bool run = changed;
        if (!run && analysisLast_ != filter_.last) {
            run = !live || lastAnalysis_ < 0.0 || now - lastAnalysis_ >= kLiveAnalysisInterval;
        }
        if (!run) {
            return;
        }
        AnalyzeRange(worker, frames_, sources_, events_, filter_, kHeavyFrameLimit, analysis_);
        recordInfo_ = ReadRecordInfo(worker, events_, frames_);
        plotSummary_ = SummarizePlots(plots_, frames_, filter_);
        diagnosis_ = Diagnose(analysis_.summary, filter_, recordInfo_, plotSummary_);
        analysisRange_ = FilterRangeText(frames_, filter_, worker.GetFirstTime());
        analysisValid_ = true;
        analysisVersion_ = filter_.version;
        analysisFirst_ = filter_.first;
        analysisLast_ = filter_.last;
        lastAnalysis_ = now;
    }

    void ProfilerApp::Frame()
    {
        session_.Update();
        compareView_.Update();
        if (session_.Generation() != seenGeneration_) {
            seenGeneration_ = session_.Generation();
            statsView_.Reset();
            frames_.Reset();
            events_.Reset();
            plots_.Reset();
            images_.Reset();
            filter_ = FrameFilter{};
            sources_.Reset();
            timeline_.Reset();
            detail_.Reset();
            updateTree_.Reset();
            updateTreeView_.Reset();
            logView_.Reset();
            analysis_ = RangeAnalysis{};
            diagnosis_.clear();
            plotSummary_ = PlotSummary{};
            recordInfo_ = RecordInfo{};
            analysisRange_.clear();
            analysisValid_ = false;
            lastAnalysis_ = -1.0;
            ResetView();
            hasSummary_ = false;
        }
        hasSummary_ = session_.ReadSummary(summary_);
        const bool live = session_.State() == SessionState::Live;
        const double now = ImGui::GetTime();
        session_.Read([&](const tracy::Worker& worker) {
            if (!worker.HasData()) {
                return;
            }
            frames_.UpdateFrames(worker, live);
            events_.Update(worker, frames_, sources_);
            logView_.Update(worker, frames_);
            plots_.Update(worker);
            images_.Update(worker);
            PrepareView(live);
            UpdateFilter();
            statsView_.Update(worker, frames_, filter_, live, now);
            UpdateAnalysis(worker, live, now);
            frames_.UpdateWaits(worker, sources_, view_.stripFirst, view_.stripFirst + kStripFrames);
            if (view_.hasSelectedFrame) {
                frames_.UpdateWaits(worker, sources_, view_.selectedFrame, view_.selectedFrame + 1);
            }
            timeline_.Update(worker, frames_, sources_, view_);
            detail_.Update(worker, frames_, sources_, view_, live, now);
            updateTree_.Update(worker, frames_, sources_, view_, filter_);
            statsView_.UpdateSelection(worker, frames_, filter_, view_, live, now);
            if (compareView_.HasRecord() && view_.tab == ViewTab::Compare) {
                compareView_.UpdateCurrent(worker, frames_, sources_, events_, plots_, filter_, RecordLabel(), live, now);
            }
        });

        HandleShortcuts();

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse
            | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBringToFrontOnFocus;
        ImGui::Begin("##root", nullptr, rootFlags);
        ImGui::PopStyleVar(2);

        DrawMenuBar();
        DrawConnectionStrip();
        DrawNotice();
        ImGui::Spacing();

        switch (session_.State()) {
        case SessionState::Empty:
            DrawEmptyState();
            break;
        case SessionState::Connecting:
        case SessionState::Loading:
            DrawWaiting();
            break;
        default:
            DrawCapture();
            break;
        }

        DrawConnectPopup();
        DrawDiscardPopup();
        ImGui::End();
    }

    void ProfilerApp::HandleShortcuts()
    {
        if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
            return;
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) {
            Request(PendingAction::OpenDialog);
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S) && session_.CanSave()) {
            saveDialogRequested_ = true;
        }
    }

    void ProfilerApp::DrawMenuBar()
    {
        if (!ImGui::BeginMenuBar()) {
            return;
        }
        const bool busy = session_.IsBusy();
        const SessionState state = session_.State();

        if (ImGui::BeginMenu("ファイル")) {
            if (ImGui::MenuItem("開く…", "Ctrl+O", false, !busy)) {
                Request(PendingAction::OpenDialog);
            }
            if (ImGui::MenuItem("保存…", "Ctrl+S", false, session_.CanSave())) {
                saveDialogRequested_ = true;
            }
            ImGui::Separator();
            const bool hasRecord = state == SessionState::Live || state == SessionState::Stopped || state == SessionState::File;
            if (ImGui::MenuItem("比べる記録を開く…", nullptr, false, hasRecord && !busy && !compareView_.IsLoading())) {
                openCompareRequested_ = true;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("保存した記録をもう 1 つ開き、「比べる」のタブで今の記録と並べます。");
            }
            if (ImGui::MenuItem("集計を書き出す…", nullptr, false, hasRecord && analysisValid_)) {
                reportRequested_ = true;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("今の範囲の集計（フレーム・診断・重い区間・重いフレーム）を Markdown で保存し、同じ文をクリップボードへも写します。");
            }
            if (ImGui::MenuItem("比べた結果を書き出す…", nullptr, false, compareView_.IsReady())) {
                compareReportRequested_ = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("終わる")) {
                RequestQuit();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("記録")) {
            const bool connecting = state == SessionState::Connecting;
            if (ImGui::MenuItem("つなぐ…", nullptr, false, !busy)) {
                openConnectPopup_ = true;
            }
            if (ImGui::MenuItem("起動を待つ", nullptr, false, !busy && !connecting && state != SessionState::Live)) {
                Request(PendingAction::WaitForLaunch);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("%s:%d のエディタが起動するまで待ち、起動の直後から受け取ります。", connectAddress_.c_str(), connectPort_);
            }
            if (ImGui::MenuItem(connecting ? "探すのをやめる" : "記録を止める", nullptr, false,
                connecting || state == SessionState::Live)) {
                session_.Stop();
            }
            int32_t frameImages = 0;
            const bool canCapture = state == SessionState::Live && session_.FindParameter(kFrameImageParameter, frameImages);
            if (ImGui::MenuItem("画面写真を撮る", nullptr, canCapture && frameImages != 0, canCapture)) {
                session_.SetParameter(kFrameImageParameter, frameImages != 0 ? 0 : 1);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("%s", canCapture
                    ? "受け取っている間、フレームごとにゲームの画面の小さな写真（320×180）を撮らせます。フレームの帯・選んだフレームの欄・重いフレームの一覧に出ます。"
                    : "v0.133.0 からのエディタにつないで受け取っている間だけ選べます。");
            }
            ImGui::Separator();
            if (ImGui::BeginMenu("目標")) {
                for (const int fps : { 30, 60, 120 }) {
                    const std::string label = std::format("{} fps（{:.1f} ms）", fps, 1000.0 / fps);
                    if (ImGui::MenuItem(label.c_str(), nullptr, view_.targetFps == fps)) {
                        view_.targetFps = fps;
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("表示")) {
            if (ImGui::MenuItem("タイムライン", nullptr, view_.tab == ViewTab::Timeline)) {
                RequestTab(ViewTab::Timeline);
            }
            if (ImGui::MenuItem("内訳", nullptr, view_.tab == ViewTab::UpdateTree)) {
                RequestTab(ViewTab::UpdateTree);
            }
            if (ImGui::MenuItem("区間の統計", nullptr, view_.tab == ViewTab::Stats)) {
                RequestTab(ViewTab::Stats);
            }
            if (ImGui::MenuItem("重いフレーム", nullptr, view_.tab == ViewTab::HeavyFrames)) {
                RequestTab(ViewTab::HeavyFrames);
            }
            if (ImGui::MenuItem("比べる", nullptr, view_.tab == ViewTab::Compare)) {
                RequestTab(ViewTab::Compare);
            }
            if (ImGui::MenuItem("ログ", nullptr, view_.tab == ViewTab::Log)) {
                RequestTab(ViewTab::Log);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("ヘルプ")) {
            if (ImGui::MenuItem("ドキュメントを開く", nullptr, false, !documentation_.empty())) {
                ::ShellExecuteW(nullptr, L"open", documentation_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            if (documentation_.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("エンジンのドキュメント（Project/Engine/Docs/index.html）が見つかりません。");
            }
            ImGui::Separator();
            ImGui::BeginDisabled();
            ImGui::MenuItem("保存した .tracy は元の Tracy（0.15.0）でも開けます");
            ImGui::EndDisabled();
            if (ImGui::MenuItem("元の Tracy の入手先を開く")) {
                ::ShellExecuteW(nullptr, L"open", L"https://github.com/wolfpld/tracy/releases", nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    void ProfilerApp::DrawConnectionStrip()
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::kPanel);
        const float height = ImGui::GetFrameHeight() + style.WindowPadding.y * 2.0f;
        ImGui::BeginChild("##strip", ImVec2(0.0f, height), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;

        const SessionState state = session_.State();
        const char* label = nullptr;
        ImVec4 color;
        StateLabel(state, session_.IsSaving(), waitingForLaunch_, label, color);
        StatusDot(color);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();

        switch (state) {
        case SessionState::Connecting:
            DetailText(std::format("{}:{}", session_.Address(), session_.Port()));
            break;
        case SessionState::Loading:
            break;
        case SessionState::Live:
        case SessionState::Stopped:
            if (hasSummary_) {
                DetailText(std::format("{}（PID {}）", summary_.program, summary_.pid));
                DetailText(std::format("{}:{}", session_.Address(), session_.Port()));
            }
            break;
        case SessionState::File:
            DetailText(std::string(Text::FileName(session_.FilePath())));
            if (hasSummary_ && !summary_.program.empty()) {
                DetailText(summary_.program);
            }
            break;
        default:
            break;
        }
        if (hasSummary_ && (state == SessionState::Live || state == SessionState::Stopped || state == SessionState::File)) {
            DetailText("記録 " + Text::FormatClock(summary_.span));
            DetailText(Text::FormatCount(summary_.frameCount) + " フレーム");
            if (!recordInfo_.version.empty()) {
                DetailText(std::format("v{}（{}）", recordInfo_.version, recordInfo_.configuration));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                    ImGui::BeginTooltip();
                    for (const std::string& line : RecordInfoLines(recordInfo_)) {
                        ImGui::TextUnformatted(line.c_str());
                    }
                    ImGui::EndTooltip();
                }
            }
        }

        // 右端のボタン
        const bool busy = session_.IsBusy();
        const char* stopLabel = (state == SessionState::Connecting) ? "やめる" : "記録を止める";
        const bool showStop = state == SessionState::Live || state == SessionState::Connecting;
        const bool showSave = state == SessionState::Stopped || state == SessionState::File;
        float width = ButtonWidth("開く…");
        if (showStop) {
            width += ButtonWidth(stopLabel) + style.ItemSpacing.x;
        }
        if (showSave) {
            width += ButtonWidth("保存…") + style.ItemSpacing.x;
        }
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + style.ItemSpacing.x * 2.0f, right - width));
        if (showStop) {
            if (ImGui::Button(stopLabel)) {
                session_.Stop();
            }
            ImGui::SameLine();
        }
        if (showSave) {
            ImGui::BeginDisabled(!session_.CanSave());
            const bool emphasize = session_.HasUnsavedData();
            if (emphasize ? Draw::AccentButton("保存…") : ImGui::Button("保存…")) {
                saveDialogRequested_ = true;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("開く…")) {
            Request(PendingAction::OpenDialog);
        }
        ImGui::EndDisabled();

        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void ProfilerApp::ResetView()
    {
        const int targetFps = view_.targetFps;
        view_ = ViewState{};
        view_.targetFps = targetFps;
    }

    void ProfilerApp::PrepareView(bool live)
    {
        const size_t count = frames_.Count();
        if (count == 0) {
            return;
        }
        if (!view_.initialized) {
            view_.initialized = true;
            view_.followLatest = live;
            view_.stripFirst = MaxStripFirst(frames_);
            if (!live) {
                // 開いた記録は、最後の 300 フレームでいちばん長いフレームを選ぶ
                size_t longest = view_.stripFirst;
                for (size_t i = view_.stripFirst; i < count; ++i) {
                    if (frames_.At(i).Duration() > frames_.At(longest).Duration()) {
                        longest = i;
                    }
                }
                SelectFrame(view_, frames_, longest);
            }
        }
        if (live && view_.followLatest) {
            view_.stripFirst = MaxStripFirst(frames_);
            const size_t latest = frames_.LastComplete();
            if (!view_.hasSelectedFrame || view_.selectedFrame != latest) {
                SelectFrame(view_, frames_, latest);
            }
        }
        view_.stripFirst = std::min(view_.stripFirst, MaxStripFirst(frames_));
    }

    void ProfilerApp::RequestTab(ViewTab tab)
    {
        view_.tab = tab;
        view_.tabRequested = true;
    }

    void ProfilerApp::UpdateFilter()
    {
        const size_t complete = CompleteFrameCount(frames_);
        size_t first = 0;
        size_t last = complete;
        if (view_.hasRange) {
            first = view_.rangeFirst;
            if (!view_.rangeToEnd) {
                last = std::max(std::min(first, complete), std::min(view_.rangeLast + 1, complete));
            }
        }
        filter_ = BuildFilter(frames_, events_, first, last, view_.includeLoading, (view_.rangeVersion << 32) ^ events_.Version());
    }

    void ProfilerApp::DrawCapture()
    {
        frameStrip_.Draw(frames_, events_, filter_, view_, session_.State() == SessionState::Live, images_);
        DrawDiagnosisBand(diagnosis_);
        ImGui::Spacing();

        if (view_.statsFilterRequested) {
            view_.statsFilterRequested = false;
            statsView_.ShowName(view_.statsFilter, view_.statsFilterGpu);
        }
        if (!ImGui::BeginTabBar("##tabs")) {
            return;
        }
        const bool requested = view_.tabRequested;
        view_.tabRequested = false;
        const ViewTab wanted = view_.tab;
        const auto flagsFor = [&](ViewTab tab) {
            return (requested && wanted == tab) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };
        if (ImGui::BeginTabItem("タイムライン", nullptr, flagsFor(ViewTab::Timeline))) {
            if (!requested) {
                view_.tab = ViewTab::Timeline;
            }
            DrawTimelineTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("内訳", nullptr, flagsFor(ViewTab::UpdateTree))) {
            if (!requested) {
                view_.tab = ViewTab::UpdateTree;
            }
            updateTreeView_.Draw(updateTree_, frames_, filter_, view_);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("区間の統計", nullptr, flagsFor(ViewTab::Stats))) {
            if (!requested) {
                view_.tab = ViewTab::Stats;
            }
            statsView_.Draw(frames_, events_, view_, plots_);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("重いフレーム", nullptr, flagsFor(ViewTab::HeavyFrames))) {
            if (!requested) {
                view_.tab = ViewTab::HeavyFrames;
            }
            heavyView_.Draw(analysis_, frames_, analysisRange_, view_, images_);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("比べる", nullptr, flagsFor(ViewTab::Compare))) {
            if (!requested) {
                view_.tab = ViewTab::Compare;
            }
            bool openRequested = false;
            bool exportRequested = false;
            compareView_.Draw(openRequested, exportRequested);
            openCompareRequested_ = openCompareRequested_ || (openRequested && !session_.IsBusy());
            compareReportRequested_ = compareReportRequested_ || exportRequested;
            ImGui::EndTabItem();
        }
        const std::string logLabel = logView_.TabLabel();
        if (ImGui::BeginTabItem(logLabel.c_str(), nullptr, flagsFor(ViewTab::Log))) {
            if (!requested) {
                view_.tab = ViewTab::Log;
            }
            logView_.Draw(frames_, view_, session_.State() == SessionState::Live);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    void ProfilerApp::DrawTimelineTab()
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float lineHeight = ImGui::GetTextLineHeight();
        const float available = ImGui::GetContentRegionAvail().x;
        const float panelWidth = std::clamp(available * 0.3f, lineHeight * 20.0f, lineHeight * 28.0f);

        ImGui::BeginChild("##timelineSide", ImVec2(std::max(1.0f, available - panelWidth - style.ItemSpacing.x), 0.0f),
            ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        timeline_.Draw(frames_, sources_, events_, plots_, view_);
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::kWindow);
        ImGui::BeginChild("##detail", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
        if (view_.hasSelectedFrame && images_.HasImage(view_.selectedFrame)) {
            images_.Image(view_.selectedFrame, std::min(ImGui::GetContentRegionAvail().x, FrameImageCache::kWidth));
            ImGui::Spacing();
        }
        detail_.Draw(frames_, view_);
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void ProfilerApp::DrawNotice()
    {
        const std::string& notice = session_.Notice();
        if (notice.empty()) {
            return;
        }
        ImVec4 color = Theme::kTextDim;
        switch (session_.NoticeLevelOf()) {
        case NoticeLevel::Warning: color = Theme::kWarn; break;
        case NoticeLevel::Error: color = Theme::kError; break;
        default: break;
        }
        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(notice.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("閉じる")) {
            session_.ClearNotice();
        }
    }

    void ProfilerApp::DrawEmptyState()
    {
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight() * 2.0f));
        ImGui::Indent(ImGui::GetTextLineHeight());
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.35f);
        ImGui::TextUnformatted("記録がありません");
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetTextLineHeight() * 60.0f);
        ImGui::TextUnformatted("Debug か Development のエディタを起動してから「つなぐ」を押すと、その記録を受け取ります。");
        ImGui::TextUnformatted("起動の重さを取るときは、先に「起動を待つ」を押してからエディタを起動します。");
        ImGui::TextUnformatted("保存した記録（.tracy）は「開く…」か、この窓へドラッグして開けます。");
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Spacing();

        const std::string connectLabel = std::format("{}:{} につなぐ", connectAddress_, connectPort_);
        if (Draw::AccentButton(connectLabel.c_str())) {
            Request(PendingAction::Connect);
        }
        ImGui::SameLine();
        if (ImGui::Button("起動を待つ")) {
            Request(PendingAction::WaitForLaunch);
        }
        ImGui::SameLine();
        if (ImGui::Button("記録を開く…")) {
            Request(PendingAction::OpenDialog);
        }
        ImGui::Unindent(ImGui::GetTextLineHeight());
    }

    void ProfilerApp::DrawWaiting()
    {
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight() * 2.0f));
        ImGui::Indent(ImGui::GetTextLineHeight());
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        if (session_.State() == SessionState::Connecting && waitingForLaunch_) {
            ImGui::Text("%s:%d のエディタの起動を待っています。", session_.Address().c_str(), session_.Port());
            ImGui::TextUnformatted("Debug か Development のエディタを起動すると、起動の直後から受け取ります。もう動いているエディタがあれば、すぐにつながってそこから受け取ります。");
        } else if (session_.State() == SessionState::Connecting) {
            ImGui::Text("%s:%d の相手を探しています。", session_.Address().c_str(), session_.Port());
            ImGui::TextUnformatted("Debug か Development のエディタを起動すると、自動でつながります。");
        } else {
            ImGui::TextUnformatted("記録を読み込んでいます…");
        }
        ImGui::PopStyleColor();
        ImGui::Unindent(ImGui::GetTextLineHeight());
    }

    void ProfilerApp::DrawConnectPopup()
    {
        if (openConnectPopup_) {
            openConnectPopup_ = false;
            std::snprintf(addressBuffer_, sizeof(addressBuffer_), "%s", connectAddress_.c_str());
            ImGui::OpenPopup(kConnectPopupId);
        }
        if (!ImGui::BeginPopupModal(kConnectPopupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        ImGui::TextUnformatted("つなぐ相手のアドレスとポート。エンジンは同じ PC からだけ受け付けます。");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(ImGui::GetTextLineHeight() * 12.0f);
        ImGui::InputText("アドレス", addressBuffer_, sizeof(addressBuffer_));
        ImGui::SetNextItemWidth(ImGui::GetTextLineHeight() * 12.0f);
        if (ImGui::InputInt("ポート", &connectPort_, 0, 0)) {
            connectPort_ = std::clamp(connectPort_, 1, 65535);
        }
        ImGui::Spacing();
        if (Draw::AccentButton("つなぐ")) {
            connectAddress_ = addressBuffer_;
            ImGui::CloseCurrentPopup();
            Request(PendingAction::Connect);
        }
        ImGui::SameLine();
        if (ImGui::Button("やめる") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void ProfilerApp::DrawDiscardPopup()
    {
        if (openDiscardPopup_) {
            openDiscardPopup_ = false;
            ImGui::OpenPopup(kDiscardPopupId);
        }
        if (!ImGui::BeginPopupModal(kDiscardPopupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }
        const bool quitting = pending_ == PendingAction::Quit;
        ImGui::TextUnformatted("受け取った記録をまだ保存していません。");
        ImGui::TextUnformatted(quitting ? "保存せずに終わりますか？" : "記録を捨てて続けますか？");
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, Theme::kError);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::FromSrgb(236, 112, 102));
        const bool discard = ImGui::Button(quitting ? "保存せずに終わる" : "捨てて続ける");
        ImGui::PopStyleColor(2);
        if (discard) {
            const PendingAction action = pending_;
            pending_ = PendingAction::None;
            ImGui::CloseCurrentPopup();
            Run(action);
        }
        ImGui::SameLine();
        if (ImGui::Button("やめる") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            pending_ = PendingAction::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
