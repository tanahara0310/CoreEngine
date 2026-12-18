#include "pch.h"
#include "WinApp.h"

#include "Input/TextInput.h"
#include "Launch/AppResource.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Profiler/ProfileZone.h"

#ifdef CORE_EDITOR
#include "Utility/CommandLine/CommandLine.h"
#include "Utility/Path/ProjectPaths.h"
#include "externals/nlohmann/single_include/nlohmann/json.hpp"

#include <filesystem>
#include <fstream>
#include <optional>
#endif // CORE_EDITOR

#include <algorithm>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "winmm.lib")

// 静的メンバの初期化

namespace CoreEngine
{
namespace
{
    // 既定を無効にしてあるのは、Esc がゲーム中のポーズに使われているため。
    // 有効にするとポーズを開く前にウィンドウが閉じる
    CVar<bool> cvQuitOnEscape{
        "sys.Window.QuitOnEscape", false,
        "Esc キーでアプリケーションを終了する（無効でも × ボタンと Alt+F4 では終了できる）" };

    /// @brief タイトルバー・タスクバー・Alt+Tab のアイコンをウィンドウ自身へ渡す
    /// @details いったん外してから渡すので、同じアイコンでも描き直される
    void SetWindowIcons(HWND hwnd)
    {
        SendMessage(hwnd, WM_SETICON, ICON_BIG, 0);
        SendMessage(hwnd, WM_SETICON, ICON_SMALL, 0);
        SendMessage(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(LoadAppIcon(false)));
        SendMessage(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(LoadAppIcon(true)));
    }

#ifdef CORE_EDITOR
    /// @brief エディタの窓を閉じたときの状態
    struct EditorWindowState
    {
        RECT normal{};           ///< 通常の窓のときの位置と大きさ（WINDOWPLACEMENT の rcNormalPosition）
        bool maximized = false;  ///< 最大化していたか
        bool fullscreen = false; ///< 全画面だったか
    };

    /// @brief 覚えた窓の状態を読み書きするか（起動の引数 --default-window があれば、どちらもしない）
    bool UsesSavedWindowState()
    {
        return !CommandLine::HasOption(L"--default-window");
    }

    std::filesystem::path EditorWindowStatePath()
    {
        return ProjectPaths::EngineRoot() / "Saved" / "EditorWindow.json";
    }

    /// @brief 覚えた窓の状態を読む
    /// @return ファイルが無い・形が違う・通常の窓の四角がどのモニターにも掛からないときは nullopt
    std::optional<EditorWindowState> LoadEditorWindowState()
    {
        std::ifstream file(EditorWindowStatePath());
        if (!file) {
            return std::nullopt;
        }
        const nlohmann::json data = nlohmann::json::parse(file, nullptr, false);
        if (data.is_discarded() || !data.is_object()) {
            return std::nullopt;
        }

        const auto normal = data.find("normal");
        if (normal == data.end() || !normal->is_array() || normal->size() != 4) {
            return std::nullopt;
        }
        for (const nlohmann::json& value : *normal) {
            if (!value.is_number_integer()) {
                return std::nullopt;
            }
        }
        const auto flag = [&data](const char* key) {
            const auto found = data.find(key);
            return found != data.end() && found->is_boolean() && found->get<bool>();
            };

        EditorWindowState state;
        state.normal = { (*normal)[0].get<LONG>(), (*normal)[1].get<LONG>(),
                         (*normal)[2].get<LONG>(), (*normal)[3].get<LONG>() };
        state.maximized = flag("maximized");
        state.fullscreen = flag("fullscreen");
        if (state.normal.right <= state.normal.left || state.normal.bottom <= state.normal.top) {
            return std::nullopt;
        }
        if (!MonitorFromRect(&state.normal, MONITOR_DEFAULTTONULL)) {
            return std::nullopt;
        }
        return state;
    }

    /// @brief 窓の状態を書く（書けなければ何もしない）
    void WriteEditorWindowState(const EditorWindowState& state)
    {
        const nlohmann::json data = {
            { "normal", { state.normal.left, state.normal.top, state.normal.right, state.normal.bottom } },
            { "maximized", state.maximized },
            { "fullscreen", state.fullscreen },
        };
        const std::filesystem::path path = EditorWindowStatePath();
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream file(path, std::ios::trunc);
        if (file) {
            file << data.dump(4) << '\n';
        }
    }
#endif // CORE_EDITOR
}

bool WinApp::QuitsOnEscape()
{
    return cvQuitOnEscape.Get();
}

HMONITOR WinApp::GetPrimaryMonitor()
{
    // 主ディスプレイは仮想画面の原点 (0, 0) を含む
    const POINT origin{ 0, 0 };
    return MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
}

WinApp* WinApp::instance_ = nullptr;
int32_t WinApp::currentClientWidthStatic_ = WinApp::kClientWidth;
int32_t WinApp::currentClientHeightStatic_ = WinApp::kClientHeight;
bool WinApp::appActive_ = true;

void WinApp::Initialize(int32_t width, int32_t height, const wchar_t* title)
{
    // DPIアウェアネスを設定（ウィンドウ作成前に必要）
    // これにより、Windowsのビットマップスケーリングを回避し、物理ピクセルで正確に描画される
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    timeBeginPeriod(1); // タイマー精度を1msに設定
    hwnd_ = nullptr;
    instance_ = this; // インスタンスポインタを設定
    currentClientWidth_ = width;
    currentClientHeight_ = height;
    currentClientWidthStatic_ = width;
    currentClientHeightStatic_ = height;
    RegisterWindowClass();
    CreateAppWindow(title);
    TextInput::Get().SetMainWindow(hwnd_);
}

// ウィンドウクラスの登録
void WinApp::RegisterWindowClass()
{
    // ウィンドウクラスの定義
    wc_ = {};
    // ウィンドウクラスのサイズ
    wc_.cbSize = sizeof(WNDCLASSEX);
    // ウィンドウプロシージャ
    wc_.lpfnWndProc = WindowProc;
    // ウィンドウクラスの名前
    wc_.lpszClassName = L"CG2WindowClass";
    // インスタンスハンドル
    wc_.hInstance = GetModuleHandleA(nullptr);
    // カーソル
    wc_.hCursor = LoadCursor(nullptr, IDC_ARROW);
    // タスクバー・Alt+Tab・タイトルバーのアイコン
    wc_.hIcon = LoadAppIcon(false);
    wc_.hIconSm = LoadAppIcon(true);
    // ウィンドウクラスの登録
    RegisterClassEx(&wc_);
}

// ウィンドウの生成
void WinApp::CreateAppWindow(const wchar_t* title)
{
    // 1280x720を基準サイズにした通常ウィンドウ（起動時に最大化表示）
    UINT style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;

    RECT windowRect = { 0, 0, currentClientWidth_, currentClientHeight_ };
    AdjustWindowRect(&windowRect, style, FALSE);
    const int windowWidth = windowRect.right - windowRect.left;
    const int windowHeight = windowRect.bottom - windowRect.top;

    // メインのモニター（主ディスプレイ）の作業領域の中央に置く。
    // 後の全画面化はウィンドウのあるモニターを使うので、全画面もメインのモニターになる
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(MONITORINFO);
    if (GetMonitorInfo(GetPrimaryMonitor(), &monitorInfo)) {
        const RECT& work = monitorInfo.rcWork;
        x = work.left + (std::max)(0, static_cast<int>(work.right - work.left - windowWidth) / 2);
        y = work.top + (std::max)(0, static_cast<int>(work.bottom - work.top - windowHeight) / 2);
    }

    // ウィンドウの生成
    hwnd_ = CreateWindowEx(
        0,                              // 拡張ウィンドウスタイル
        wc_.lpszClassName,             // ウィンドウクラス名
        title,                         // タイトルバーの文字列
        style, // ウィンドウスタイル
        x,                             // ウィンドウのX座標
        y,                             // ウィンドウのY座標
        windowWidth,                   // ウィンドウの横幅
        windowHeight,                  // ウィンドウの縦幅
        nullptr,                       // 親ウィンドウのハンドル
        nullptr,                       // メニューハンドル
        wc_.hInstance,                 // インスタンスハンドル
        nullptr);                      // その他のパラメータ

    SetWindowIcons(hwnd_);

#ifdef CORE_EDITOR
    // エディタは前回閉じたときの状態で開く（覚えた状態が無ければ、主モニターで最大化する）
    RestoreWindowState();
#else
    // 起動時はボーダーレス全画面。ただしこの時点では表示しない。
    // SW_SHOWMAXIMIZED ではタイトルバーとタスクバーが残るので「全画面」にはならない。
    // ここでジオメトリだけ先に適用するのはクライアントサイズを確定させるため
    // （遅らせると RT を 1280x720 で作った直後にモニタ解像度で作り直すことになる）。
    SetFullscreen(true);
#endif // CORE_EDITOR
}

#ifdef CORE_EDITOR
void WinApp::RestoreWindowState()
{
    if (!UsesSavedWindowState()) {
        return;
    }
    const std::optional<EditorWindowState> saved = LoadEditorWindowState();
    if (!saved) {
        return;
    }

    // 非表示のまま、通常の窓の位置と大きさだけを当てる
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(WINDOWPLACEMENT);
    GetWindowPlacement(hwnd_, &placement);
    placement.flags = 0;
    placement.showCmd = SW_HIDE;
    placement.rcNormalPosition = saved->normal;
    SetWindowPlacement(hwnd_, &placement);

    startShowCommand_ = saved->maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    if (saved->fullscreen) {
        SetFullscreen(true);
    }
}

void WinApp::SaveWindowState() const
{
    if (!hwnd_ || !isMainWindowShown_ || !UsesSavedWindowState()) {
        return;
    }

    // 全画面のときは、通常の窓へ戻すための退避情報を書く
    WINDOWPLACEMENT placement = windowedPlacement_;
    if (!isFullscreen_) {
        placement.length = sizeof(WINDOWPLACEMENT);
        if (!GetWindowPlacement(hwnd_, &placement)) {
            return;
        }
    }

    EditorWindowState state;
    state.normal = placement.rcNormalPosition;
    state.maximized = placement.showCmd == SW_SHOWMAXIMIZED
        || (placement.showCmd == SW_SHOWMINIMIZED && (placement.flags & WPF_RESTORETOMAXIMIZED) != 0);
    state.fullscreen = isFullscreen_;
    WriteEditorWindowState(state);
}
#endif // CORE_EDITOR

void WinApp::ShowMainWindow()
{
    if (!hwnd_ || isMainWindowShown_) {
        return;
    }

    // このフラグを立ててから ShowWindow する。以降の SetFullscreen（Alt+Enter）は
    // 通常どおり ShowWindow を伴う
    isMainWindowShown_ = true;

    ShowWindow(hwnd_, GetStartupShowCommand());
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
}

void WinApp::SetFullscreen(bool fullscreen)
{
    if (!hwnd_ || isFullscreen_ == fullscreen) {
        return;
    }

    if (fullscreen) {
        // 戻り先（スタイルと配置）を退避
        windowedStyle_ = GetWindowLongPtr(hwnd_, GWL_STYLE);
        windowedPlacement_.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(hwnd_, &windowedPlacement_);

        // 起動時（非表示のまま全画面化する経路）では showCmd が SW_HIDE になる。
        // そのまま復元すると Alt+Enter でウィンドウモードへ戻した瞬間に消えるので、
        // 全画面でないときに見せる形（最大化か通常の窓）へ直しておく
        if (windowedPlacement_.showCmd == SW_HIDE) {
            windowedPlacement_.showCmd = startShowCommand_;
        }

        HMONITOR monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(MONITORINFO);
        if (!GetMonitorInfo(monitor, &monitorInfo)) {
            return;
        }
        const RECT& monitorRect = monitorInfo.rcMonitor;

        // 枠と各種ボタンを外す（タイトルバーが消える）
        SetWindowLongPtr(hwnd_, GWL_STYLE,
            (windowedStyle_ & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU))
            | WS_POPUP);

        // rcWorkArea ではなく rcMonitor を使うこと。
        // rcWorkArea はタスクバーを除いた領域なので、そこに合わせるとタスクバーが残る。
        SetWindowPos(hwnd_, HWND_TOP,
            monitorRect.left, monitorRect.top,
            monitorRect.right - monitorRect.left,
            monitorRect.bottom - monitorRect.top,
            SWP_NOOWNERZORDER | SWP_FRAMECHANGED);

        // 起動シーケンス中（ShowMainWindow 前）はここで表示してはいけない。
        // 表示した瞬間から「メッセージを処理しない全画面ウィンドウ」になる
        if (isMainWindowShown_) {
            ShowWindow(hwnd_, SW_SHOW);
        }
        isFullscreen_ = true;
    } else {
        SetWindowLongPtr(hwnd_, GWL_STYLE, windowedStyle_);
        SetWindowPlacement(hwnd_, &windowedPlacement_);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        // タイトルバーが戻ったので、アイコンを渡し直す
        SetWindowIcons(hwnd_);
        isFullscreen_ = false;
    }
}

// ウィンドウプロシージャ
LRESULT CALLBACK WinApp::WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    // ゲームの入力欄へ打っている間は、文字とキーをそちらへ渡す（エディタへは流さない）
    LRESULT textResult = 0;
    if (TextInput::Get().HandleWindowMessage(hwnd, msg, wparam, lparam, textResult)) {
        return textResult;
    }

#ifdef CORE_EDITOR
    // ImGuiの処理を優先する
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) {
        return true;
    }

#endif // CORE_EDITOR

    // メッセージに応じて固有の処理を行う
    switch (msg) {
        // アプリが前面に出た／引っ込んだ（このアプリの全ウィンドウへ届く）
    case WM_ACTIVATEAPP: {
        const bool active = (wparam != FALSE);
        if (active != appActive_) {
            CORE_PROFILE_EVENT("窓", active ? "前面になった" : "背面になった");
        }
        appActive_ = active;
        break;
    }

        // Alt+Enter で全画面 / 通常ウィンドウを切り替える
    case WM_SYSKEYDOWN:
        if (wparam == VK_RETURN && instance_ != nullptr) {
            constexpr LPARAM kAltDownBit = 1LL << 29;
            if (lparam & kAltDownBit) {
                instance_->ToggleFullscreen();
                return 0;
            }
        }
        break;

        // Esc でアプリケーションを終了する（既定は無効。sys.Window.QuitOnEscape で切り替える）
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            // ゲーム中の Esc はポーズメニューが受ける。ここで閉じてはいけない
            if (!QuitsOnEscape()) {
                break;
            }
#ifdef CORE_EDITOR
            // 名前入力などの最中に消えてしまわないよう、
            // ImGui がテキスト入力を受け取っている間は無視する
            if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) {
                break;
            }
#endif
            // × ボタンと同じ経路を通す
            PostMessage(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;

        // ウィンドウが破棄された時
    case WM_DESTROY:
#ifdef CORE_EDITOR
        if (instance_ != nullptr && hwnd == instance_->hwnd_) {
            instance_->SaveWindowState();
        }
#endif // CORE_EDITOR
        // OSに対して、アプリの終了を伝える
        PostQuitMessage(0);
        return 0;

        // ウィンドウサイズが変更された時
    case WM_SIZE:
        if (instance_ != nullptr && wparam != SIZE_MINIMIZED) {
            // 新しいクライアント領域のサイズを取得
            RECT clientRect;
            GetClientRect(hwnd, &clientRect);
            int32_t newWidth = clientRect.right - clientRect.left;
            int32_t newHeight = clientRect.bottom - clientRect.top;

            // サイズが実際に変更された場合のみコールバックを呼び出す
            if (newWidth > 0 && newHeight > 0 &&
                (newWidth != instance_->currentClientWidth_ || newHeight != instance_->currentClientHeight_)) {

                instance_->currentClientWidth_ = newWidth;
                instance_->currentClientHeight_ = newHeight;
                currentClientWidthStatic_ = newWidth;
                currentClientHeightStatic_ = newHeight;

                // コールバックが設定されていれば呼び出す
                if (instance_->resizeCallback_) {
                    instance_->resizeCallback_(newWidth, newHeight);
                }
            }
        }
        return 0;
    }

    // 標準のメッセージ処理を行う
    return DefWindowProc(hwnd, msg, wparam, lparam);
}

// メッセージ処理
bool WinApp::ProcessMessage()
{
    MSG msg{};
    // キューが空になるまで全メッセージを処理（1件ずつだと入力がキューに滞留し遅延する）
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        // ウィンドウが破棄されたら終了
        if (msg.message == WM_QUIT) {
            return true;
        }
        // メッセージを処理
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return false;
}

void WinApp::RequestQuit()
{
    if (hwnd_) {
        PostMessage(hwnd_, WM_CLOSE, 0, 0);
    }
}

// ウィンドウの破棄
void WinApp::CloseAppWindow()
{
    CloseWindow(hwnd_);
    UnregisterClass(wc_.lpszClassName, wc_.hInstance);
    instance_ = nullptr; // インスタンスポインタをクリア
}
}
