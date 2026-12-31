#include "pch.h"
#include "RenderManager.h"
#include "IGBufferRenderer.h"
#include "GameObject/GameObject.h"
#include "GameObject/Component/Render/IRenderableComponent.h"
#include "Camera/Camera.h"
#include "Camera/View/ViewInfo.h"
#include "Math/MathCore.h"
#include "Graphics/RHI/Debug/GpuStageScope.h"
#include <algorithm>


namespace CoreEngine
{
    void RenderManager::Initialize(ID3D12Device* device) {
        // 描画パスタイプのデフォルト優先度を設定
        ResetPassTypePriorities();
        (void)device; // 未使用警告を回避
    }

    void RenderManager::RegisterRenderer(RenderPassType type, std::unique_ptr<IRenderer> renderer) {
        renderers_[type] = std::move(renderer);
    }

    IRenderer* RenderManager::GetRenderer(RenderPassType type) {
        auto it = renderers_.find(type);
        if (it != renderers_.end()) {
            return it->second.get();
        }
        return nullptr;
    }

    void RenderManager::AddRenderItem(RenderItem item) {
        item.registrationOrder = registrationCounter_++;
        item.sortKey = ResolveRenderOrder(item);

        if (item.passType == RenderPassType::UI || item.passType == RenderPassType::UIText) {
            // 画面固定の UI はトーンマップと画面演出の後に重ねる
            overlayDrawQueue_.push_back(std::move(item));
        } else if (item.passType == RenderPassType::Line) {
            // ラインは水面と半透明より後の専用パス（LineQueuePass）で描く
            lineDrawQueue_.push_back(std::move(item));
        } else if (item.kind == RenderItemKind::WaterSurface) {
            waterDrawQueue_.push_back(std::move(item));
        } else if (item.kind == RenderItemKind::SkyBox) {
            skyDrawQueue_.push_back(std::move(item));
        } else if (item.kind == RenderItemKind::Transparent) {
            transparentDrawQueue_.push_back(std::move(item));
        } else {
            // 不透明の Model/SkinnedModel は投入時に Deferred（GBuffer）経路へ振り分ける。
            // それ以外（パーティクル・ライン・スプライト・透過ブレンド等）は Forward 経路。
            const bool isOpaqueModel =
                (item.passType == RenderPassType::Model || item.passType == RenderPassType::SkinnedModel)
                && item.blendMode == BlendMode::kBlendModeNone;
            if (isOpaqueModel) {
                opaqueDrawQueue_.push_back(std::move(item));
            } else {
                drawQueue_.push_back(std::move(item));
            }
        }

        isQueueSorted_ = false;
    }

    const ViewInfo* RenderManager::GetViewForPass(RenderPassType passType, RenderViewType viewType) const {
        if (!frameViews_) {
            return nullptr;
        }

        // UI はスクリーン固定座標でビュー非依存
        if (passType == RenderPassType::UI) {
            return nullptr;
        }

        const ViewInfo& view = frameViews_->Get(viewType);

        return view.isValid ? &view : nullptr;
    }

    void RenderManager::DrawGBufferPass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType,
        GpuTimestampProfiler* profiler) {
        if (opaqueDrawQueue_.empty() || !cmdList) {
            return;
        }

        EnsureQueueSorted();

        // BeginGBufferPass() は IGBufferRenderer を実装するレンダラーのみが対応する
        IRenderer* modelRenderer   = GetRenderer(RenderPassType::Model);
        IRenderer* skinnedRenderer = GetRenderer(RenderPassType::SkinnedModel);
        auto* modelGBuffer   = dynamic_cast<IGBufferRenderer*>(modelRenderer);
        auto* skinnedGBuffer = dynamic_cast<IGBufferRenderer*>(skinnedRenderer);
        const ViewInfo* currentView = GetViewForPass(RenderPassType::Model, viewType);
        const Camera* currentCamera = currentView ? currentView->camera : nullptr;

        if (modelRenderer) {
            modelRenderer->SetCamera(currentCamera);
        }
        if (skinnedRenderer) {
            skinnedRenderer->SetCamera(currentCamera);
        }

        const auto isSkipped = [](const RenderItem& cmd) {
            return !cmd.object || cmd.object->IsMarkedForDestroy();
        };

        // [first, last) の描画を 1 つのレンダラーで記録し、描いた数を返す
        const auto drawRun = [&](IGBufferRenderer* gbuffer, IRenderer* renderer, size_t first, size_t last) {
            gbuffer->BeginGBufferPass(cmdList);
            uint64_t drawn = 0;
            for (size_t i = first; i < last; ++i) {
                const RenderItem& cmd = opaqueDrawQueue_[i];
                if (isSkipped(cmd)) {
                    continue;
                }
                DrawViewInfo view{};
                view.view = currentView;
                view.cmdList = cmdList;
                view.viewType = viewType;
                view.isGBufferPass = true;
                if (cmd.renderable) {
                    cmd.renderable->RenderItemAt(view, cmd.renderIndex);
                } else {
                    cmd.object->Draw(view);
                }
                ++drawn;
            }
            renderer->EndPass();
            return drawn;
        };

        // 投入時に GBuffer 経路へ振り分けられた不透明 Model/SkinnedModel のみを描画する。
        // 飛ばす物を除いて同じ passType が続く間を 1 つのまとまりとして描く。
        const size_t count = opaqueDrawQueue_.size();
        size_t first = 0;
        while (first < count) {
            if (isSkipped(opaqueDrawQueue_[first])) {
                ++first;
                continue;
            }
            const RenderPassType passType = opaqueDrawQueue_[first].passType;
            size_t last = first + 1;
            while (last < count && (isSkipped(opaqueDrawQueue_[last]) || opaqueDrawQueue_[last].passType == passType)) {
                ++last;
            }

            if (passType == RenderPassType::Model && modelGBuffer) {
                GpuStageScope stage(cmdList, profiler, "GBuffer Model", GpuTimingCategory::GBufferDetail);
                stage.AddCount("描いた物", drawRun(modelGBuffer, modelRenderer, first, last));
            } else if (passType == RenderPassType::SkinnedModel && skinnedGBuffer) {
                GpuStageScope stage(cmdList, profiler, "GBuffer SkinnedModel", GpuTimingCategory::GBufferDetail);
                stage.AddCount("描いた物", drawRun(skinnedGBuffer, skinnedRenderer, first, last));
            }
            first = last;
        }
    }

    void RenderManager::DrawMainQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType) {
        if ((drawQueue_.empty() && (deferredLightingActive_ || opaqueDrawQueue_.empty())) || !cmdList) {
            return;
        }

        EnsureQueueSorted();

        // Deferred 経路が無効な場合のみ、不透明キューを Forward でフォールバック描画する。
        if (!deferredLightingActive_ && !opaqueDrawQueue_.empty()) {
            RenderNormalPassQueue(cmdList, opaqueDrawQueue_, viewType);
        }

        RenderNormalPassQueue(cmdList, drawQueue_, viewType);
    }

    void RenderManager::DrawWaterQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType) {
        // 水面は GameView 限定（WaterSurfacePass の IsEnabledForView と同じ制約）
        if (viewType != RenderViewType::GameView) {
            return;
        }
        if (waterDrawQueue_.empty() || !cmdList) {
            return;
        }

        EnsureQueueSorted();
        RenderNormalPassQueue(cmdList, waterDrawQueue_, viewType);
    }

    void RenderManager::DrawLineQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType) {
        if (lineDrawQueue_.empty() || !cmdList) {
            return;
        }

        EnsureQueueSorted();
        RenderNormalPassQueue(cmdList, lineDrawQueue_, viewType);
    }

    void RenderManager::DrawSkyQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType) {
        if (skyDrawQueue_.empty() || !cmdList) {
            return;
        }

        EnsureQueueSorted();
        RenderNormalPassQueue(cmdList, skyDrawQueue_, viewType);
    }

    void RenderManager::DrawTransparentQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType) {
        if (transparentDrawQueue_.empty() || !cmdList) {
            return;
        }

        EnsureQueueSorted();
        RenderNormalPassQueue(cmdList, transparentDrawQueue_, viewType);
    }

    void RenderManager::DrawOverlayQueuePass(ID3D12GraphicsCommandList* cmdList, RenderViewType viewType) {
        if (overlayDrawQueue_.empty() || !cmdList) {
            return;
        }

        EnsureQueueSorted();
        RenderNormalPassQueue(cmdList, overlayDrawQueue_, viewType);
    }

    IRenderer* RenderManager::ResolveRendererForPass(RenderPassType passType) {
        if (IRenderer* renderer = GetRenderer(passType)) {
            return renderer;
        }

        if (passType == RenderPassType::WaterSurface) {
            return GetRenderer(RenderPassType::Model);
        }

        return nullptr;
    }

    void RenderManager::RenderNormalPassQueue(
        ID3D12GraphicsCommandList* cmdList,
        const std::vector<RenderItem>& queue,
        RenderViewType viewType) {
        RenderPassType currentPass = RenderPassType::Invalid;
        BlendMode currentBlendMode = BlendMode::kBlendModeNone;
        IRenderer* currentRenderer = nullptr;
        const ViewInfo* currentView = nullptr;

        for (const auto& cmd : queue) {
            // GameObjectManagerで事前フィルタリング済み
            // 削除マークのみチェック（更新中に削除マークされた可能性があるため）
            // object == nullptr は「パス起動専用アイテム」（Line パスの合成アイテム。
            // ClearQueue 参照）で、パスの Begin/End だけを駆動し Draw は呼ばない。
            if (cmd.object && cmd.object->IsMarkedForDestroy()) {
                continue;
            }

            if (!renderDebugLines_ && cmd.passType == RenderPassType::Line) {
                continue;
            }

            // 不透明 Model/SkinnedModel は AddRenderItem 時点で opaqueDrawQueue_（Deferred 経路）へ
            // 振り分け済みのため、ここでのスキップ判定は不要。

            const bool passChanged = cmd.passType != currentPass;
            const bool blendChanged = cmd.blendMode != currentBlendMode;

            // パスが切り替わったら処理
            if (passChanged) {
                // 前のパスを終了
                if (currentRenderer) {
                    currentRenderer->EndPass();
                }

                // 新しいパスを開始
                currentPass = cmd.passType;
                currentBlendMode = cmd.blendMode;
                currentRenderer = ResolveRendererForPass(currentPass);
                if (currentRenderer) {

                    // パスに応じたビューを取得
                    currentView = GetViewForPass(currentPass, viewType);
                    currentRenderer->SetCamera(currentView ? currentView->camera : nullptr);

                    currentRenderer->BeginPass(cmdList, cmd.blendMode);
                } else {
#ifdef _DEBUG
                    OutputDebugStringA("WARNING: Renderer not found for pass type!\n");
#endif
                    currentRenderer = nullptr;
                    currentView = nullptr;
                }
            } else if (blendChanged && currentRenderer) {
                // 同一パス内でブレンドモードが変わった場合はPSOを切り替え
                currentBlendMode = cmd.blendMode;
                currentRenderer->BeginPass(cmdList, cmd.blendMode);
            }

            // オブジェクトを描画（パス起動専用アイテムは object を持たない）。
            // パーティクルのようにレンダラーへ描画を頼む型も、頼むのはコンポーネントの側
            if (currentRenderer && cmd.object) {
                DrawViewInfo view{};
                view.view = currentView;
                view.cmdList = cmdList;
                view.viewType = viewType;
                view.isGBufferPass = false;
                if (cmd.renderable) {
                    cmd.renderable->RenderItemAt(view, cmd.renderIndex);
                } else {
                    cmd.object->Draw(view);
                }
            }
        }

        // 最後のパスを終了
        if (currentRenderer) {
            currentRenderer->EndPass();
        }
    }

    bool RenderManager::HasLitForwardItems() const {
        const auto isLit = [](const RenderItem& item) {
            return item.passType == RenderPassType::Model || item.passType == RenderPassType::SkinnedModel
                || item.passType == RenderPassType::ModelParticle || item.receivesLight;
        };
        return !waterDrawQueue_.empty() || std::any_of(drawQueue_.begin(), drawQueue_.end(), isLit)
            || std::any_of(transparentDrawQueue_.begin(), transparentDrawQueue_.end(), isLit);
    }

    void RenderManager::ClearQueue() {
        drawQueue_.clear();
        opaqueDrawQueue_.clear();
        skyDrawQueue_.clear();
        transparentDrawQueue_.clear();
        waterDrawQueue_.clear();
        lineDrawQueue_.clear();
        overlayDrawQueue_.clear();

        // Line パス起動用の合成アイテム。パス実行はアイテム駆動なので、これが無いと
        // Line アイテム 0 のフレームで EndPass（ラインソース回収とフラッシュ）が走らず、
        // LineManager 経由の線（スケルトン表示等）が描かれず溜まり続ける。
        RenderItem lineKick{};
        lineKick.object = nullptr;   // Draw は呼ばれない（RenderNormalPassQueue が null を許容）
        lineKick.passType = RenderPassType::Line;
        lineKick.blendMode = BlendMode::kBlendModeNormal;
        AddRenderItem(lineKick);

        // グリッドも同じくアイテムを持たないパス（描画は GridRenderer::EndPass が 1 ドロー出すだけ）。
        // これが無いとパスが起動せず、グリッドが一切描かれない。
        RenderItem gridKick{};
        gridKick.object = nullptr;
        gridKick.passType = RenderPassType::Grid;
        gridKick.blendMode = BlendMode::kBlendModeNormal;
        AddRenderItem(gridKick);
        registrationCounter_ = 0;
        isQueueSorted_ = false;
    }

    void RenderManager::SetPassTypePriority(RenderPassType type, int priority) {
        passTypePriorities_[type] = priority;
    }

    int RenderManager::GetPassTypePriority(RenderPassType type) const {
        auto it = passTypePriorities_.find(type);
        if (it != passTypePriorities_.end()) {
            return it->second;
        }
        // 未登録パスタイプはデフォルトとして enum 値 × 100 を返す
        return static_cast<int>(type) * 100;
    }

    void RenderManager::ResetPassTypePriorities() {
        // デフォルト優先度（間隔 100 でユーザーが中間値を挿入しやすくする）
        passTypePriorities_[RenderPassType::Model] = 100;
        passTypePriorities_[RenderPassType::SkinnedModel] = 200;
        passTypePriorities_[RenderPassType::SkyBox] = 300;
        passTypePriorities_[RenderPassType::WaterSurface] = 350;
        passTypePriorities_[RenderPassType::ModelParticle] = 400;
        passTypePriorities_[RenderPassType::Grid] = 450;      // 不透明の後・デバッグラインの下
        passTypePriorities_[RenderPassType::Line] = 500;
        passTypePriorities_[RenderPassType::Particle] = 600;
        passTypePriorities_[RenderPassType::GpuParticle] = 650;
        passTypePriorities_[RenderPassType::Sprite] = 700;
        passTypePriorities_[RenderPassType::Text3D] = 750;   // ワールド空間の文字。3D の中身の最後・UI の下
        passTypePriorities_[RenderPassType::UI] = 800;       // UI は常に最後（最前面）
        passTypePriorities_[RenderPassType::UIText] = 850;   // テキストは UI の上に載せる
    }

    void RenderManager::EnsureQueueSorted() {
        if (!isQueueSorted_) {
            SortDrawQueue();
            isQueueSorted_ = true;
        }
    }

    void RenderManager::SortDrawQueue() {
        CORE_PROFILE_ZONE("SortDrawQueue");
        AssignViewDepth(transparentDrawQueue_);
        SortRenderQueue(drawQueue_);
        SortRenderQueue(opaqueDrawQueue_);
        SortRenderQueue(skyDrawQueue_);
        SortRenderQueue(transparentDrawQueue_);
        SortRenderQueue(waterDrawQueue_);
        SortRenderQueue(lineDrawQueue_);
        SortRenderQueue(overlayDrawQueue_);
    }

    void RenderManager::AssignViewDepth(std::vector<RenderItem>& queue) const {
        const ViewInfo* const view = frameViews_ ? &frameViews_->GameView() : nullptr;
        if (!view || !view->isValid) {
            return;
        }
        for (RenderItem& item : queue) {
            if (item.object) {
                const Vector3 position = item.sortPosition ? *item.sortPosition : item.object->GetWorldPosition();
                item.viewDepth = MathCore::CoordinateTransform::TransformCoord(position, view->viewMatrix).z;
            }
        }
    }

    void RenderManager::SortRenderQueue(std::vector<RenderItem>& queue) {
        // ソート優先順位: ①ソートレイヤー ②レイヤー内の順 ③sortKey（小さいほど先）
        //                 ④奥行き（奥から） ⑤passType（レンダラー切り替えの最小化）
        //                 ⑥blendMode（ブレンドステート切り替えの最小化） ⑦登録順
        std::stable_sort(queue.begin(), queue.end(),
            [](const RenderItem& a, const RenderItem& b) {
                if (a.sortingLayer != b.sortingLayer) {
                    return a.sortingLayer < b.sortingLayer;
                }
                if (a.orderInLayer != b.orderInLayer) {
                    return a.orderInLayer < b.orderInLayer;
                }
                if (a.sortKey != b.sortKey) {
                    return a.sortKey < b.sortKey;
                }
                if (a.viewDepth != b.viewDepth) {
                    return a.viewDepth > b.viewDepth;
                }
                if (a.passType != b.passType) {
                    return static_cast<int>(a.passType) < static_cast<int>(b.passType);
                }
                if (a.blendMode != b.blendMode) {
                    return static_cast<int>(a.blendMode) < static_cast<int>(b.blendMode);
                }
                return a.registrationOrder < b.registrationOrder;
            });
    }

    int RenderManager::ResolveRenderOrder(const RenderItem& item) const {
        if (item.renderOrderOverride) {
            return *item.renderOrderOverride;
        }

        int renderOrder = GetPassTypePriority(
            item.sortPassType != RenderPassType::Invalid ? item.sortPassType : item.passType);
        if (item.blendMode != BlendMode::kBlendModeNone) {
            renderOrder += 10000;
        }

        return renderOrder;
    }
}
