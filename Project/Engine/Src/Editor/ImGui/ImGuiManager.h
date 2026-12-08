#pragma once

#include <d3d12.h>
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include <dxgi1_6.h>
#include <memory>
#include <wrl.h>

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h>

#include "DockingUI.h"
#ifdef CORE_EDITOR
#include "CanvasViewport.h"
#include "ProjectView.h"
#endif

// 前方宣言
namespace CoreEngine {
    class GraphicsCore;
    class PostEffectManager;
    class GameDebugUI;
}

namespace CoreEngine
{
/// @brief ImGui管理クラス
class ImGuiManager {
public:
/// @brief 初期化
/// @param hwnd
/// @param device
/// @param swaoChainDesc
/// @param srvHeap
void Initialize(HWND hwnd, CoreEngine::GraphicsCore* dxCommon);

/// @brief ImGuiの開始処理
/// @param postEffectManager PostEffectManagerへのポインタ（オプション）
/// @param gameDebugUI GameDebugUIへのポインタ（オプション）
    void Begin(CoreEngine::PostEffectManager* postEffectManager = nullptr, CoreEngine::GameDebugUI* gameDebugUI = nullptr);

/// @brief ImGuiの終了処理
void End();

/// @brief ImGuiの描画
/// @param commandList
void Draw();

/// @brief 終了処理
void Finalize();

/// @brief Gameビューポートを描画（PostEffectPass完了後、ImGui::Render前に呼ぶこと）
/// @param dxCommon GraphicsCoreへのポインタ
/// @param postEffectManager PostEffectManagerへのポインタ
void DrawGameViewport(GraphicsCore* dxCommon, PostEffectManager* postEffectManager, GameDebugUI* gameDebugUI = nullptr);

/// @brief 副ビューポート（メインウィンドウ外へ出した ImGui ウィンドウ）を描画する
/// @details メインビューポートの Present 完了後に呼ぶこと。副ウィンドウは
///          imgui のプラットフォーム層が自前のスワップチェーンとコマンドキューで描画するため、
///          エンジンのコマンドリスト記録中に呼んではいけない。
void RenderPlatformWindows();

/// @brief ドッキングUIへのアクセッサ
/// @return ドッキングUIへのポインタ
DockingUI* GetDockingUI() const { return dockingUI_.get(); }

/// @brief エディタUI（メニューバー・ドックスペース・各パネル）を表示中か
/// @details false のとき Game ビューをウィンドウ全面に描く。絵だけ確認したいときの一時退避用。
bool IsEditorUiVisible() const { return editorUiVisible_; }

/// @brief エディタUIの表示/非表示を切り替える
void ToggleEditorUi() { editorUiVisible_ = !editorUiVisible_; }

/// @brief 次に描く Game の窓の絵を差し替える（描いたら戻る。全面表示と映像専用ウィンドウには使わない）
/// @param handle 出す絵の SRV（ptr が 0 ならポストエフェクトの最終出力）
void SetGameViewTexture(D3D12_GPU_DESCRIPTOR_HANDLE handle) { gameViewTexture_ = handle; }

/// @brief 前に描いた Game の窓の絵の幅 [px]（まだ描いていなければ 0）
float GetGameViewImageWidth() const { return gameViewImageWidth_; }

#ifdef CORE_EDITOR
/// @brief Canvasプレビュービューポートへのアクセッサ
/// @return CanvasViewportへのポインタ
CanvasViewport* GetCanvasViewport() const { return canvasViewport_.get(); }

/// @brief プロジェクトビューへのアクセッサ
/// @return プロジェクトビューへのポインタ
ProjectView* GetProjectView() const { return projectView_.get(); }
#endif

/// @brief ウィンドウハンドルの取得
/// @return HWND
HWND GetHwnd() const { return hwnd_; }

private:
    HWND hwnd_ = nullptr; // ウィンドウハンドル
    GraphicsCore* dxCommon_ = nullptr; // DirectX共通クラスへのポインタ

    /// @brief ImGui のフォントテクスチャ用に確保した SRV スロット
    /// @note ヒープ先頭を決め打ちで使うと他の SRV と衝突する（実際に事故った）
    DescriptorHandle fontDescriptor_{};

    // サブモジュール
    std::unique_ptr<DockingUI> dockingUI_ = std::make_unique<DockingUI>();
#ifdef CORE_EDITOR
    std::unique_ptr<CanvasViewport> canvasViewport_ = std::make_unique<CanvasViewport>();
    std::unique_ptr<ProjectView> projectView_ = std::make_unique<ProjectView>();
#endif

    bool editorUiVisible_ = true; ///< false = Game のみ全面表示（F11 で切り替え）
    D3D12_GPU_DESCRIPTOR_HANDLE gameViewTexture_{}; ///< 次に描く Game の窓の絵（ptr が 0 ならポストエフェクトの最終出力）
    float gameViewImageWidth_ = 0.0f;               ///< 前に描いた Game の窓の絵の幅 [px]

private: // メンバ関数
    /// @brief Game ビューをメインビューポート全面へ描く（エディタUI非表示時）
    /// @param textureHandle 表示するテクスチャの SRV
    void DrawFullscreenGameViewport(D3D12_GPU_DESCRIPTOR_HANDLE textureHandle);


    /// @brief フレームの開始
    void StartNewFrame();

public: // エディタの外（ランチャー）でも同じ見た目にするための関数
    /// @brief エディタの配色と余白を今の ImGui のコンテキストへ当てる
    static void ApplyCustomTheme();

    /// @brief エディタのフォント（日本語と記号）を今の ImGui のコンテキストへ読む
    /// @param dpiScale ウィンドウの DPI の倍率
    static void LoadFonts(float dpiScale);
};
}
