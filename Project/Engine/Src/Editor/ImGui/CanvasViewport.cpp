#include "pch.h"
#include "CanvasViewport.h"

#ifdef CORE_EDITOR

#include "EngineSystem/EngineSystem.h"
#include "Scene/SceneManager.h"
#include "GameObject/GameObjectManager.h"
#include "GameObject/GameObject.h"
#include "Graphics/Texture/TextureManager.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Render/UI/UIRenderer.h"
#include "Editor/Command/EditorCommand.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/ImGuiManager.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/ImGui/Gizmo.h"
#include "UI/RectTransformComponent.h"
#include "UI/UIAnchor.h"
#include "UI/UIImageComponent.h"
#include "UI/UITextComponent.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace CoreEngine
{
    namespace
    {
        // tile_black.png のパス（Engine 側固定）
        constexpr const char* kBackgroundTexturePath = "tile_black.png";

        /// @brief キャンバス座標を、いま描いている板の上の座標へ写す
        ImVec2 ToScreen(const Vector2& canvasPoint, const ImVec2& canvasMin, const Vector2& scale)
        {
            return ImVec2(canvasMin.x + canvasPoint.x * scale.x,
                          canvasMin.y + canvasPoint.y * scale.y);
        }

        /// @brief いま描いている板の上の座標を、キャンバス座標へ戻す
        Vector2 ToCanvas(const ImVec2& screenPoint, const ImVec2& canvasMin, const Vector2& scale)
        {
            return { (screenPoint.x - canvasMin.x) / scale.x,
                     (screenPoint.y - canvasMin.y) / scale.y };
        }

        /// @brief 画面上の 4 隅（回転込み）
        struct ScreenQuad
        {
            ImVec2 tl, tr, bl, br;
            ImVec2 center;
        };

        /// @brief 画面上の矩形（回転を見ない）
        struct ScreenRect
        {
            ImVec2 min;
            ImVec2 max;
        };

        /// @brief 形そのものは `RectTransformComponent` が持つ。ここは板の上へ写すだけ
        /// @note 「基準解像度で回してから画面へ引き伸ばす」順序は実際の描画と同じ。
        ///       逆にすると縦横比の違う画面で回転がずれる
        ScreenQuad ComputeImageQuad(const RectTransformComponent& rect,
                                    const ImVec2& canvasMin,
                                    const Vector2& referenceSize,
                                    const Vector2& scale)
        {
            const UIQuad quad = rect.GetCanvasQuad(referenceSize);
            ScreenQuad out;
            out.tl = ToScreen(quad.topLeft, canvasMin, scale);
            out.tr = ToScreen(quad.topRight, canvasMin, scale);
            out.br = ToScreen(quad.bottomRight, canvasMin, scale);
            out.bl = ToScreen(quad.bottomLeft, canvasMin, scale);
            out.center = ToScreen(rect.GetCanvasPivot(referenceSize), canvasMin, scale);
            return out;
        }

        ScreenRect ComputeImageRect(const RectTransformComponent& rect,
                                    const ImVec2& canvasMin,
                                    const Vector2& referenceSize,
                                    const Vector2& scale)
        {
            const UIRect bounds = rect.GetCanvasBounds(referenceSize);
            ScreenRect out;
            out.min = ToScreen(bounds.min, canvasMin, scale);
            out.max = ToScreen(bounds.max, canvasMin, scale);
            return out;
        }

        /// @brief 点が要素の上にあるか（当たり判定は `RectTransformComponent` が持つ）
        bool PointInElement(const ImVec2& point, const RectTransformComponent& rect,
                            const ImVec2& canvasMin, const Vector2& referenceSize,
                            const Vector2& scale)
        {
            return rect.ContainsCanvasPoint(ToCanvas(point, canvasMin, scale), referenceSize);
        }

        /// @brief 点線を引く
        void AddDashedLine(ImDrawList* drawList, const ImVec2& from, const ImVec2& to, ImU32 color)
        {
            constexpr float kDash = 6.0f;
            const float dx = to.x - from.x;
            const float dy = to.y - from.y;
            const float length = std::sqrt(dx * dx + dy * dy);
            if (length <= 0.0f) { return; }
            for (float at = 0.0f; at < length; at += kDash * 2.0f) {
                const float end = (std::min)(at + kDash, length);
                drawList->AddLine(ImVec2(from.x + dx * at / length, from.y + dy * at / length),
                    ImVec2(from.x + dx * end / length, from.y + dy * end / length), color, 1.0f);
            }
        }

        /// @brief アンカーの印（小さな三角。先がアンカーの点を指す）
        void AddAnchorMark(ImDrawList* drawList, const ImVec2& point, float signX, float signY, ImU32 color)
        {
            constexpr float kSize = 7.0f;
            drawList->AddTriangleFilled(point,
                ImVec2(point.x + signX * kSize, point.y + signY * kSize * 0.45f),
                ImVec2(point.x + signX * kSize * 0.45f, point.y + signY * kSize), color);
        }

        /// @brief 控えた配置を UI トランスフォームへ書き戻す
        void ApplyLayout(RectTransformComponent& rect, const UILayout& layout)
        {
            rect.SetLayout(layout);
        }

        /// @brief 配置の変更を、控えた配置へ戻す・やり直すコマンドとして履歴へ積む
        /// @param before 変更する前の配置
        /// @note 変更した後の配置は、最初に戻すときに控える
        void PushLayoutCommand(RectTransformComponent& rect, const UILayout& before, std::string label)
        {
            Editor::EditorCommandStack::Get().Push(
                std::make_unique<Editor::ComponentStateCommand<RectTransformComponent, UILayout>>(
                    std::move(label), rect, before,
                    [](RectTransformComponent& target) { return target.GetLayout(); },
                    [](RectTransformComponent& target, const UILayout& layout) { ApplyLayout(target, layout); }));
        }

        /// @brief 2 つの配置が同じか
        bool SameLayout(const UILayout& a, const UILayout& b)
        {
            return a.anchorMin.x == b.anchorMin.x && a.anchorMin.y == b.anchorMin.y
                && a.anchorMax.x == b.anchorMax.x && a.anchorMax.y == b.anchorMax.y
                && a.scale.x == b.scale.x && a.scale.y == b.scale.y
                && a.anchoredPos.x == b.anchoredPos.x && a.anchoredPos.y == b.anchoredPos.y
                && a.pivot.x == b.pivot.x && a.pivot.y == b.pivot.y
                && a.size.x == b.size.x && a.size.y == b.size.y
                && a.rotation == b.rotation
                && a.sortOrder == b.sortOrder;
        }

    } // anonymous namespace

    const UILayout& CanvasViewport::CanvasElement::Layout() const
    {
        return rect->GetLayout();
    }

    ObjectId CanvasViewport::GetSelectionId() const
    {
        if (!sceneDebugEditor_) {
            return selectedObjectId_;
        }
        const GameObject* const selected = sceneDebugEditor_->GetSelectedObject();
        return selected ? selected->GetObjectId() : ObjectId{};
    }

    void CanvasViewport::SetSelection(GameObject* object)
    {
        selectedObjectId_ = object ? object->GetObjectId() : ObjectId{};
        if (sceneDebugEditor_) { sceneDebugEditor_->SelectObject(object); }
    }

    const CanvasViewport::CanvasElement* CanvasViewport::FindSelected(
        const std::vector<CanvasElement>& elements) const
    {
        const ObjectId selection = GetSelectionId();
        if (!selection.IsValid()) { return nullptr; }
        for (const CanvasElement& element : elements) {
            if (element.object->GetObjectId() == selection) { return &element; }
        }
        return nullptr;
    }

    void CanvasViewport::Initialize(EngineSystem* engine)
    {
        engine_ = engine;

        auto& tm = TextureManager::GetInstance();
        auto handle = tm.Load(kBackgroundTexturePath);
        backgroundTextureHandlePtr_ = static_cast<unsigned long long>(handle.gpuHandle.ptr);

        DirectX::TexMetadata meta = tm.GetMetadata(kBackgroundTexturePath);
        backgroundTextureSize_.x = static_cast<float>(meta.width);
        backgroundTextureSize_.y = static_cast<float>(meta.height);
    }

    void CanvasViewport::DrawCanvasViewport(unsigned long long gameTextureHandlePtr,
        SceneDebugEditor* sceneDebugEditor)
    {
        if (!engine_) { return; }

        sceneDebugEditor_ = sceneDebugEditor;

        // 背景にゲームの描画結果そのものを敷けるか。
        // 敷けるなら UI の模写は一切せず、ギズモだけを重ねる（＝見えているものが結果）
        const bool useLivePreview = (gameTextureHandlePtr != 0);

        if (!ImGui::Begin("Canvas", nullptr,
            ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoBackground)) {
            ImGui::End();
            return;
        }

        ImVec2 contentRegionSize = ImGui::GetContentRegionAvail();
        if (contentRegionSize.x <= 1.0f || contentRegionSize.y <= 1.0f) {
            ImGui::End();
            return;
        }

        // UIRenderer から「基準解像度」を取得（Game ビューが UI 配置に使っているのと同じサイズ）
        Vector2 referenceSize = { 1280.0f, 720.0f };
        if (auto* renderManager = engine_->GetService<RenderManager>()) {
            if (auto* uiRenderer = renderManager->GetRendererAs<UIRenderer>(RenderPassType::UI)) {
                referenceSize = uiRenderer->GetScreenSize();
            }
        }

        // UI・カメラは基準解像度の縦横比で描いているので、Canvas も同じ比率で表示する。
        // クライアント領域の縦横比に合わせてはいけない：描画ターゲットは
        // クライアント領域サイズだが中身は基準解像度の比率で描かれており、
        // 「描画結果の矩形全体 = 基準解像度の矩形全体」で対応が取れる
        const float aspect = referenceSize.x / referenceSize.y;

        float drawW = contentRegionSize.x;
        float drawH = drawW / aspect;
        if (drawH > contentRegionSize.y) {
            drawH = contentRegionSize.y;
            drawW = drawH * aspect;
        }

        // 基準解像度 → 描画領域のスケール係数。
        // 縦横比が基準解像度と違う画面では x と y で値が変わるので Vector2 で持つ
        const Vector2 scale = { drawW / referenceSize.x, drawH / referenceSize.y };

        ImVec2 contentPos = ImGui::GetCursorScreenPos();
        float offsetX = (contentRegionSize.x - drawW) * 0.5f;
        float offsetY = (contentRegionSize.y - drawH) * 0.5f;

        ImVec2 canvasMin = ImVec2(contentPos.x + offsetX, contentPos.y + offsetY);
        ImVec2 canvasMax = ImVec2(canvasMin.x + drawW,    canvasMin.y + drawH);

        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // 背景：ゲームの描画結果（無ければ tile_black.png）
        if (useLivePreview) {
            drawList->AddImage(
                static_cast<ImTextureID>(gameTextureHandlePtr),
                canvasMin, canvasMax);
        } else if (backgroundTextureHandlePtr_ != 0) {
            drawList->AddImage(
                static_cast<ImTextureID>(backgroundTextureHandlePtr_),
                canvasMin, canvasMax);
        } else {
            drawList->AddRectFilled(canvasMin, canvasMax, IM_COL32(20, 20, 20, 255));
        }

        auto* sceneManager = engine_->GetSceneManager();
        auto* gom = sceneManager ? sceneManager->GetCurrentGameObjectManager() : nullptr;
        if (!gom) {
            ImGui::Dummy(contentRegionSize);
            ImGui::End();
            return;
        }

        // UI トランスフォームを持つオブジェクトを集める
        std::vector<CanvasElement> elements;
        elements.reserve(64);
        for (const auto& obj : gom->GetAllObjects()) {
            if (!obj || !obj->IsActive() || obj->IsMarkedForDestroy()) { continue; }

            RectTransformComponent* const rect = obj->GetComponent<RectTransformComponent>();
            if (!rect || !rect->IsActiveInHierarchy()) { continue; }
            elements.push_back(CanvasElement{ obj.get(), rect,
                obj->GetComponent<UIImageComponent>(), obj->GetComponent<UITextComponent>() });
        }
        // 描く順（描画順の小さい順。同じなら画像の後に文字。親子があれば親の直後に子）に並べ、後ろほど手前にする
        std::stable_sort(elements.begin(), elements.end(),
            [](const CanvasElement& a, const CanvasElement& b) {
                const int orderA = a.rect->GetPointerOrder();
                const int orderB = b.rect->GetPointerOrder();
                if (orderA != orderB) { return orderA < orderB; }
                const int passA = (a.text != nullptr) ? 1 : 0;
                const int passB = (b.text != nullptr) ? 1 : 0;
                return passA < passB;
            });

        drawList->PushClipRect(canvasMin, canvasMax, true);

        // ライブプレビューでは背景がそのまま結果なので、ここで描き足すと二重になる
        for (const CanvasElement& element : elements) {
            if (useLivePreview) { break; }

            ScreenQuad quad = ComputeImageQuad(*element.rect, canvasMin, referenceSize, scale);

            if (element.image && element.image->IsEnabled()) {
                D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle = element.image->GetTextureGpuHandle();
                if (gpuHandle.ptr == 0) { continue; }

                Vector4 color = element.image->GetColor();
                ImU32 imColor = ImGui::ColorConvertFloat4ToU32(
                    ImVec4(color.x, color.y, color.z, color.w));

                // 回転を反映するため AddImageQuad を使用
                drawList->AddImageQuad(
                    static_cast<ImTextureID>(gpuHandle.ptr),
                    quad.tl, quad.tr, quad.br, quad.bl,
                    ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f),
                    ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f),
                    imColor);
            } else if (element.text && element.text->IsEnabled()) {
                // 背景が渡らなかったときの退避表示。
                // MSDF アトラスは ImGui の DrawList では描けない（中央値の再構成と
                // 距離場のアンチエイリアスが要る）ので、枠と ImGui フォントで
                // 「どこに何があるか」だけ分かるようにする
                const Vector4 color = element.text->GetColor();
                const ImU32 imColor = ImGui::ColorConvertFloat4ToU32(
                    ImVec4(color.x, color.y, color.z, color.w));

                drawList->AddQuad(quad.tl, quad.tr, quad.br, quad.bl,
                    IM_COL32(120, 190, 230, 90), 1.0f);
                drawList->AddText(quad.tl, imColor, element.text->GetText().c_str());
            }
        }

        drawList->PopClipRect();

        // ─── ツールバー（左上） ────────────────────────────────────
        // 背景はゲームの絵なので、下敷きを敷かないと文字が読めなくなる
        constexpr float kToolbarPad = 6.0f;
        const float toolbarHeight = ImGui::GetFrameHeight() + kToolbarPad * 2.0f;
        drawList->AddRectFilled(
            ImVec2(canvasMin.x, canvasMin.y),
            ImVec2(canvasMax.x, canvasMin.y + toolbarHeight),
            IM_COL32(18, 18, 22, 190));

        ImGui::SetCursorScreenPos(ImVec2(canvasMin.x + kToolbarPad, canvasMin.y + kToolbarPad));
        ImGui::Checkbox("Edit Mode", &editMode_);

        // Edit モードのときだけ、UI を追加できるようにする
        if (editMode_) {
            DrawCreateUI();

            ImGui::SameLine();
            ImGui::TextDisabled("クリックで選択 / ギズモで移動・回転・拡縮（W E R）/ 矢印キーで微調整");
        } else if (!useLivePreview) {
            ImGui::SameLine();
            ImGui::TextDisabled("（簡易表示：実際の字形は Game ビューを参照）");
        }

        // ─── マウス座標を基準解像度系へ変換 ─────────────────────────
        ImVec2 mousePos = ImGui::GetMousePos();
        // ツールバーのボタンや、手前に重なった別ウィンドウの上では要素を掴ませない。
        // 矩形の内外だけで判定すると「Edit Mode を押したら背後の文字も選ばれる」ことになる
        bool mouseInCanvas = (mousePos.x >= canvasMin.x && mousePos.x <= canvasMax.x &&
                              mousePos.y >= canvasMin.y && mousePos.y <= canvasMax.y) &&
                             ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered();

        if (editMode_) {
            // ─── Edit モード：ギズモ操作 ───────────────────────────
            HandleGizmoInteraction(elements, canvasMin, ImVec2(drawW, drawH),
                                   referenceSize, scale,
                                   mousePos, mouseInCanvas,
                                   drawList);
            HandleKeyboardNudge(elements);
        } else if (mouseInCanvas) {
            // ─── 実行時の挙動：手前の押せる画像から、乗せる・押すを判定する ───
            for (int i = static_cast<int>(elements.size()) - 1; i >= 0; --i) {
                UIImageComponent* const image = elements[i].image;
                if (!image || !image->IsEnabled() || !image->IsInteractable()) { continue; }

                const RectTransformComponent& transform = *elements[i].rect;
                if (!PointInElement(mousePos, transform, canvasMin, referenceSize, scale)) { continue; }

                ScreenRect rect = ComputeImageRect(transform, canvasMin, referenceSize, scale);
                drawList->AddRectFilled(rect.min, rect.max, IM_COL32(255, 255, 255, 30));
                image->InvokeOnHover();

                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    drawList->AddRect(rect.min, rect.max, IM_COL32(255, 220, 0, 200), 0.0f, 0, 2.0f);
                    image->InvokeOnClick();
                }
                break;
            }
        }

        ImGui::Dummy(contentRegionSize);

        ImGui::End();
    }

    // ════════════════════════════════════════════════════════════════
    //  Edit モード：矢印キーでの微調整
    // ════════════════════════════════════════════════════════════════
    void CanvasViewport::HandleKeyboardNudge(const std::vector<CanvasElement>& elements)
    {
        // 矢印キーを全部離したら、次に押したときに新しい履歴を積む
        const bool anyArrowDown =
            ImGui::IsKeyDown(ImGuiKey_LeftArrow) || ImGui::IsKeyDown(ImGuiKey_RightArrow) ||
            ImGui::IsKeyDown(ImGuiKey_UpArrow) || ImGui::IsKeyDown(ImGuiKey_DownArrow);
        if (!anyArrowDown) {
            nudgeRecorded_ = false;
        }

        // 文字入力中に矢印キーを奪うと、インスペクタの入力欄でカーソルが動かせなくなる
        if (ImGui::GetIO().WantTextInput) { return; }

        const CanvasElement* selected = FindSelected(elements);
        if (!selected) { return; }

        // 1px 単位で置きたい場面と、大きく寄せたい場面の両方があるので Shift で切り替える
        const float step = ImGui::GetIO().KeyShift ? 10.0f : 1.0f;

        Vector2 delta{ 0.0f, 0.0f };
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow,  true)) { delta.x -= step; }
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) { delta.x += step; }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow,    true)) { delta.y -= step; }
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow,  true)) { delta.y += step; }
        if (delta.x == 0.0f && delta.y == 0.0f) { return; }

        // 押している間の移動は 1 回の Undo で戻す
        if (!nudgeRecorded_) {
            PushLayoutCommand(*selected->rect, selected->Layout(), selected->object->GetName() + " を動かす");
            nudgeRecorded_ = true;
        }

        const Vector2 pos = selected->Layout().anchoredPos;
        selected->rect->SetAnchoredPosition({ pos.x + delta.x, pos.y + delta.y });
    }

    // ════════════════════════════════════════════════════════════════
    //  Edit モード：UI の追加
    // ════════════════════════════════════════════════════════════════
    void CanvasViewport::DrawCreateUI()
    {
        // 作った UI は選択の共有先で選ぶので、共有先が無ければ出さない
        if (!sceneDebugEditor_) { return; }

        ImGui::SameLine();
        if (ImGui::Button("＋ テキスト")) {
            sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Text);
        }
        ImGui::SameLine();
        if (ImGui::Button("＋ 画像")) {
            sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Image);
        }
    }

    // ════════════════════════════════════════════════════════════════
    //  Edit モード：選択とギズモ操作
    // ════════════════════════════════════════════════════════════════
    void CanvasViewport::HandleGizmoInteraction(
        const std::vector<CanvasElement>& elements,
        const ImVec2& canvasMin,
        const ImVec2& canvasSize,
        const Vector2& referenceSize,
        const Vector2& scale,
        const ImVec2& mousePos,
        bool mouseInCanvas,
        ImDrawList* drawList)
    {
        // ギズモは Canvas ウィンドウの描画リストへ出す。
        // 指定しないと最前面のウィンドウへ描かれて Canvas の上に乗らない
        Gizmo::Prepare(canvasMin, canvasSize);
        ImGuizmo::SetDrawlist(drawList);

        // W / E / R でモードを切り替える。Game ビューと同じ割り当てにしておかないと、
        // 「Canvas ではショートカットが効かない」という食い違いが残る。
        // 文字入力中はインスペクタの入力欄へ譲る
        if (sceneDebugEditor_ && mouseInCanvas && !ImGui::GetIO().WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
                sceneDebugEditor_->SetGizmoMode(Gizmo::Mode::Translate);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
                sceneDebugEditor_->SetGizmoMode(Gizmo::Mode::Rotate);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
                sceneDebugEditor_->SetGizmoMode(Gizmo::Mode::Scale);
            }
        }

        // 操作モードはツールバーとも共有する。
        // UI だけ別の操作系になっていると、掴み方を覚え直すことになる
        const Gizmo::Mode mode = sceneDebugEditor_
            ? sceneDebugEditor_->GetGizmoMode()
            : Gizmo::Mode::Translate;

        // ─── ①ギズモ操作 ───────────────────────────────────────
        const CanvasElement* selected = FindSelected(elements);
        if (selected) {
            // 掴む前の配置を控えておき、離したときに履歴へ積む
            if (!Gizmo::IsUsing()) {
                gizmoStartLayout_ = selected->Layout();
                gizmoTargetId_ = selected->object->GetObjectId();
            }

            // 親があれば親の座標で動かす
            UILayout layout = selected->Layout();
            UIGizmoFrame frame;
            UIRect parentRect;
            frame.hasParent = selected->rect->ComputeParentFrame(referenceSize, parentRect, frame.parentToCanvas);
            UILayout zero = layout;
            zero.anchoredPos = { 0.0f, 0.0f };
            frame.anchorBase = zero.CalculatePivotPosition(parentRect);
            const Vector2 actualSize = layout.CalculateSize(parentRect);
            frame.sizeBase = { actualSize.x - layout.size.x, actualSize.y - layout.size.y };
            if (Gizmo::ManipulateUI(layout, referenceSize, mode, frame)) {
                selected->rect->SetAnchoredPosition(layout.anchoredPos);
                selected->rect->SetRotation(layout.rotation);

                // 大きさは拡縮モードのときだけ渡す。
                // 行列の分解は移動でもスケールを誤差ぶん揺らすので、
                // 毎回渡すと「動かしただけで文字に合わせる枠が固定になる」
                if (mode == Gizmo::Mode::Scale) {
                    selected->rect->SetSize(layout.size);
                }
            }

            const bool isUsing = Gizmo::IsUsing();
            if (wasGizmoUsing_ && !isUsing && gizmoTargetId_ == selected->object->GetObjectId() &&
                !SameLayout(gizmoStartLayout_, selected->Layout())) {
                PushLayoutCommand(*selected->rect, gizmoStartLayout_, selected->object->GetName() + " を動かす");
            }
            wasGizmoUsing_ = isUsing;
        } else {
            wasGizmoUsing_ = false;
            gizmoTargetId_ = {};
        }

        // ─── ②クリックで選択 ───────────────────────────────────
        // ギズモを掴んでいる / 触れている間は選択を変えない。
        // 変えてしまうと、ハンドルを掴んだ瞬間に別の要素へ飛ぶ
        if (mouseInCanvas && !Gizmo::IsUsing() && !Gizmo::IsOver() &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const CanvasElement* picked = nullptr;
            for (int i = static_cast<int>(elements.size()) - 1; i >= 0; --i) {
                if (!elements[i].object->IsPickable()) {
                    continue;
                }
                if (PointInElement(mousePos, *elements[i].rect, canvasMin, referenceSize, scale)) {
                    picked = &elements[i];
                    break;
                }
            }
            SetSelection(picked ? picked->object : nullptr);
        }

        // ─── ③選択枠 ──────────────────────────────────────────
        // 掴む場所はギズモなので、枠は「どこが選ばれているか」を示すだけ
        selected = FindSelected(elements);
        if (selected) {
            // 親の四角を点線で出す
            if (const RectTransformComponent* const parent = selected->rect->GetParent()) {
                const ScreenQuad parentQuad = ComputeImageQuad(*parent, canvasMin, referenceSize, scale);
                constexpr ImU32 kParentColor = IM_COL32(255, 255, 255, 150);
                AddDashedLine(drawList, parentQuad.tl, parentQuad.tr, kParentColor);
                AddDashedLine(drawList, parentQuad.tr, parentQuad.br, kParentColor);
                AddDashedLine(drawList, parentQuad.br, parentQuad.bl, kParentColor);
                AddDashedLine(drawList, parentQuad.bl, parentQuad.tl, kParentColor);
            }

            // アンカーの四隅を小さな三角で出す（1 点に重なっていれば 4 つが集まる）
            const UILayout& layout = selected->Layout();
            constexpr ImU32 kAnchorColor = IM_COL32(255, 255, 255, 230);
            const auto mark = [&](float x, float y, float signX, float signY) {
                const Vector2 point = selected->rect->GetAnchorCanvasPoint({ x, y }, referenceSize);
                AddAnchorMark(drawList, ToScreen(point, canvasMin, scale), signX, signY, kAnchorColor);
            };
            mark(layout.anchorMin.x, layout.anchorMin.y, -1.0f, -1.0f);
            mark(layout.anchorMax.x, layout.anchorMin.y, 1.0f, -1.0f);
            mark(layout.anchorMax.x, layout.anchorMax.y, 1.0f, 1.0f);
            mark(layout.anchorMin.x, layout.anchorMax.y, -1.0f, 1.0f);

            ScreenQuad quad = ComputeImageQuad(*selected->rect, canvasMin, referenceSize, scale);
            drawList->AddQuad(quad.tl, quad.tr, quad.br, quad.bl,
                IM_COL32(0, 200, 255, 220), 2.0f);
        }
    }

} // namespace CoreEngine

#endif // CORE_EDITOR
