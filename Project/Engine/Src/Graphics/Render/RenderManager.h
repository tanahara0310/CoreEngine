#pragma once

#include "IRenderer.h"
#include "RenderItem.h"
#include "RenderPassType.h"
#include "DrawViewInfo.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Math/Matrix/Matrix4x4.h"
#include <d3d12.h>
#include <unordered_map>
#include <vector>
#include <memory>
#include <functional>

// 前方宣言
namespace CoreEngine {
    class Camera;
    class FrameViews;
    class GpuTimestampProfiler;
    struct ViewInfo;
}

namespace CoreEngine
{
    /// @brief レンダリング全体を自動管理するマネージャー
    class RenderManager {
    public:
        /// @brief 初期化
        /// @param device D3D12デバイス
        void Initialize(ID3D12Device* device);

        /// @brief レンダラーを登録
        /// @param type 描画パスタイプ
        /// @param renderer レンダラーのユニークポインタ
        void RegisterRenderer(RenderPassType type, std::unique_ptr<IRenderer> renderer);

        /// @brief レンダラーを取得
        /// @param type 描画パスタイプ
        /// @return レンダラーポインタ
        IRenderer* GetRenderer(RenderPassType type);

        /// @brief レンダラーを型を指定して取得
        /// @tparam T 取得したいレンダラーの型
        /// @param type 描画パスタイプ
        /// @return 未登録か T でなければ nullptr
        template <typename T>
        T* GetRendererAs(RenderPassType type) {
            return dynamic_cast<T*>(GetRenderer(type));
        }

        /// @brief 今フレームのビュー群を設定（EngineSystem がフレーム先頭で 1 回呼ぶ）
        /// @details 描画キュー実行はここから ViewInfo を引く。カメラを直接参照しないため、
        ///          パスごとに違う行列を使う事故が起きない。
        /// @param frameViews フレーム内不変のビュー群（フレーム終了まで生存すること）
        void SetFrameViews(const CoreEngine::FrameViews* frameViews) { frameViews_ = frameViews; }

        /// @brief 描画項目をキューに追加
        /// @param item 描画する RenderItem
        void AddRenderItem(RenderItem item);

    // 各 Draw*Pass は記録先コマンドリストを引数で受け取る（呼び出し元は context.cmdList を渡す）。
    // viewType もパスが context.viewSettings.viewType から明示的に渡す。
    // 省略時は GameView（RenderGraph を経由しないレガシー呼び出し向け）。

    /// @brief G-Bufferパスのみ描画（不透明 Model / SkinnedModel を蓄積）
    /// @param profiler モデルの種類ごとの時間を測る計測器（nullptr なら Tracy の区間と PIX マーカーだけ）
    void DrawGBufferPass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView,
        GpuTimestampProfiler* profiler = nullptr);

    /// @brief 通常 RenderItem キューのみ描画する
    void DrawMainQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView);

    /// @brief 水面 RenderItem キューのみ描画する
    void DrawWaterQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView);

    /// @brief このフレームに描く水面があるか
    bool HasWaterSurfaceItems() const { return !waterDrawQueue_.empty(); }

    /// @brief ライトで照らす物を、不透明の後に重ねて描くか（半透明のモデル・水面・モデルの粒・光を受ける板ポリの粒）
    bool HasLitForwardItems() const;

    /// @brief ライン RenderItem キューのみ描画する
    /// @details 水面と半透明を描いた後に呼ぶ。
    void DrawLineQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView);

    /// @brief Sky RenderItem キューのみ描画する
    void DrawSkyQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView);

    /// @brief Transparent RenderItem キューのみ描画する
    void DrawTransparentQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView);

    /// @brief 画面固定の UI（UI / UIText）のキューのみ描画する
    /// @details トーンマップと画面演出の後の色へ重ねる（UIOverlay エフェクトが呼ぶ）。
    ///          指定色は sRGB として扱い、UI のシェーダーがリニアへ直して書く
    void DrawOverlayQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType = RenderViewType::GameView);

    /// @brief 描画パスタイプの描画順序優先度を設定（小さいほど先に描画）
    /// @param type 描画パスタイプ
    /// @param priority 優先度値
    void SetPassTypePriority(RenderPassType type, int priority);

    /// @brief 描画パスタイプの描画順序優先度を取得
    /// @param type 描画パスタイプ
    /// @return 現在の優先度値
    int GetPassTypePriority(RenderPassType type) const;

    /// @brief 全パスタイプの優先度をデフォルト値にリセット
    void ResetPassTypePriorities();

    /// @brief フレーム終了時にキューをクリア
    void ClearQueue();

        /// @brief デバッグライン描画の有効/無効を設定
        void SetDebugLineRenderingEnabled(bool enabled) { renderDebugLines_ = enabled; }

        /// @brief Deferred ライティング経路が有効かを設定する
        /// @details true（既定）: 不透明 Model/SkinnedModel は投入時に GBuffer キューへ
        ///          振り分けられ、DeferredLighting で描画される。
        ///          false: Forward 経路にフォールバックし、不透明キューを Forward で描画する
        ///          （デバッグ用途）。
        void SetDeferredLightingActive(bool active) { deferredLightingActive_ = active; }

    private:
        std::vector<RenderItem> drawQueue_;
        std::vector<RenderItem> opaqueDrawQueue_; ///< Deferred 経路（GBuffer）へ振り分けた不透明 Model/SkinnedModel
        std::vector<RenderItem> skyDrawQueue_;
        std::vector<RenderItem> transparentDrawQueue_;
        std::vector<RenderItem> waterDrawQueue_;
        std::vector<RenderItem> lineDrawQueue_; ///< 水面合成後に描くライン専用キュー
        std::vector<RenderItem> overlayDrawQueue_; ///< トーンマップ後に重ねる画面固定の UI
        std::unordered_map<RenderPassType, std::unique_ptr<IRenderer>> renderers_;
        std::unordered_map<RenderPassType, int> passTypePriorities_;  ///< 描画パスタイプごとの描画順序優先度
        size_t registrationCounter_ = 0;
        bool isQueueSorted_ = false;

    // フレームごとに設定されるコンテキスト
    const CoreEngine::FrameViews* frameViews_ = nullptr;

    bool renderDebugLines_ = true;

    // Deferred ライティング経路の有効フラグ
    // true: 不透明 Model/SkinnedModel は opaqueDrawQueue_（GBuffer 経路）で描画される
    // false: Forward フォールバック（DrawMainQueuePass が不透明キューも描画する）
        bool deferredLightingActive_ = true;

        /// @brief 描画パスごとにソート
        void SortDrawQueue();

        /// @brief 必要な場合のみ描画キューをソート
        void EnsureQueueSorted();

    /// @brief 描画パスタイプ・ビュー種別に対応する ViewInfo を取得
    /// @param passType 描画パスタイプ（UI はビュー非依存）
    /// @param viewType 実行中のビュー種別
    /// @return ビュー情報（該当なしなら nullptr）
    const CoreEngine::ViewInfo* GetViewForPass(RenderPassType passType, RenderViewType viewType) const;

    /// @brief 指定キューに対する通常（Forward 系）描画パス
    /// @param cmdList 記録先コマンドリスト
    /// @param viewType 実行中のビュー種別（DrawViewInfo として各オブジェクトへ渡す）
    void RenderNormalPassQueue(
        ID3D12GraphicsCommandList* cmdList,
        const std::vector<RenderItem>& queue,
        RenderViewType viewType);

    /// @brief 指定キューを描画順にソートする
    /// @details ソートレイヤー → レイヤー内の順 → sortKey → 奥行き（奥から）の順で比べる。
    void SortRenderQueue(std::vector<RenderItem>& queue);

    /// @brief 半透明キューの各アイテムへ、ゲームビューのカメラの前方への距離を書く
    void AssignViewDepth(std::vector<RenderItem>& queue) const;

    /// @brief RenderItem の実効描画順を解決する
    int ResolveRenderOrder(const RenderItem& item) const;

    /// @brief 指定パスに対応するレンダラーを解決する
    IRenderer* ResolveRendererForPass(RenderPassType passType);
};
}
