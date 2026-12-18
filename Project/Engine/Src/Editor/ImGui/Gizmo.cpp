#include "pch.h"
#include "Gizmo.h"
#include "GameObject/GameObject.h"
#include "GameObject/Component/Transform/ITransformSource.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "Math/MathCore.h"
#include "Camera/Camera.h"
#include "WorldTransform/WorldTransform.h"
#include "Utility/CVar/CVar.h"
#include <algorithm>
#include <numbers>

namespace CoreEngine
{
    ImVec2 Gizmo::viewportPos_ = ImVec2(0, 0);
    ImVec2 Gizmo::viewportSize_ = ImVec2(0, 0);
    bool Gizmo::over_ = false;
    int Gizmo::overFrame_ = -2;

    // 度数からラジアンへの変換
    constexpr float kDegToRad = static_cast<float>(std::numbers::pi) / 180.0f;
    // ラジアンから度数への変換
    constexpr float kRadToDeg = 180.0f / static_cast<float>(std::numbers::pi);

    namespace
    {
        // CVar はファイルスコープの static で定義する（レジストリへの登録が起動時に済む）
        CVar<bool> cvWorldSpace{
            "d.Gizmo.WorldSpace", false,
            "シーンビューの移動と回転のギズモを、オブジェクトの向きでなくワールドの X・Y・Z に合わせる（拡縮はいつもオブジェクトの向き）",
            CVarRange{}, CVarFlags::NoUI };
    }

    bool Gizmo::IsWorldSpace()
    {
        return cvWorldSpace.Get();
    }

    void Gizmo::SetWorldSpace(bool worldSpace)
    {
        cvWorldSpace.Set(worldSpace);
    }

    void Gizmo::Prepare(const ImVec2& viewportPos, const ImVec2& viewportSize)
    {
        viewportPos_ = viewportPos;
        viewportSize_ = viewportSize;

        // ImGuizmoのビューポート設定
        ImGuizmo::SetRect(viewportPos.x, viewportPos.y, viewportSize.x, viewportSize.y);
        
        // ImGuizmoを有効化
        ImGuizmo::Enable(true);
    }

    bool Gizmo::Manipulate(GameObject* object, const Camera* camera, Mode mode)
    {
        if (!object || !camera) {
            return false;
        }

        // ギズモの操作タイプを設定
        ImGuizmo::OPERATION operation;
        switch (mode) {
        case Mode::Translate:
            operation = ImGuizmo::TRANSLATE;
            break;
        case Mode::Rotate:
            operation = ImGuizmo::ROTATE;
            break;
        case Mode::Scale:
            operation = ImGuizmo::SCALE;
            break;
        default:
            operation = ImGuizmo::TRANSLATE;
            break;
        }

        // トランスフォームを持たないオブジェクト（デバッグ線など）は対象外
        auto* source = object->GetComponent<ITransformSource>();
        if (!source) return false;

        Matrix4x4 viewMatrix       = camera->GetViewMatrix();
        Matrix4x4 projectionMatrix = camera->GetProjectionMatrix();

        // ワールド行列は、階層（親）を持ちうる TransformComponent があればそれを使う。
        // 無い場合は SRT から組み立てる。
        Matrix4x4 worldMatrix;
        const WorldTransform* parent = nullptr;
        if (auto* transformComponent = object->GetComponent<TransformComponent>()) {
            worldMatrix = transformComponent->Get().GetWorldMatrix();
            parent = transformComponent->Get().GetParent();
        } else {
            worldMatrix = MathCore::Matrix::MakeAffine(
                source->GetScale(), source->GetRotate(), source->GetTranslate());
        }

        // ImGuizmoで操作（拡縮は ImGuizmo がどちらの向きでもオブジェクトの向きで行う）
        ImGuizmo::SetOrthographic(camera->IsOrthographic());
        const ImGuizmo::MODE space = IsWorldSpace() ? ImGuizmo::WORLD : ImGuizmo::LOCAL;

        bool changed = ImGuizmo::Manipulate(
            &viewMatrix.m[0][0],
            &projectionMatrix.m[0][0],
            operation,
            space,
            &worldMatrix.m[0][0]
        );
        RememberOver();

        // トランスフォームが変更された場合、オブジェクトに反映
        if (changed) {
            // 書き戻すのは親から見た値なので、親があればワールド行列から親の行列を外す
            // （world = local * parentWorld の逆算）
            Matrix4x4 localMatrix = worldMatrix;
            if (parent) {
                localMatrix = worldMatrix * MathCore::Matrix::Inverse(parent->GetWorldMatrix());
            }

            // ローカル行列から位置、回転、スケールを抽出
            // 注意: DecomposeMatrixToComponentsは回転を度数法で返す
            Vector3 translation, rotationDegrees, scale;
            ImGuizmo::DecomposeMatrixToComponents(
                &localMatrix.m[0][0],
                &translation.x,
                &rotationDegrees.x,
                &scale.x
            );

            // オブジェクトのトランスフォームを更新（実体の型を問わず ITransformSource 経由）
            source->SetTranslate(translation);

            // 回転は度数からラジアンに変換
            source->SetRotate(Vector3(
                rotationDegrees.x * kDegToRad,
                rotationDegrees.y * kDegToRad,
                rotationDegrees.z * kDegToRad
            ));

            source->SetScale(scale);
        }

        return changed;
    }

    bool Gizmo::ManipulatePoint(Vector3& position, const Camera* camera)
    {
        if (!camera) {
            return false;
        }

        Matrix4x4 viewMatrix = camera->GetViewMatrix();
        Matrix4x4 projectionMatrix = camera->GetProjectionMatrix();

        // 点なので回転とスケールは単位のまま。平行移動だけを行列へ載せる。
        // 回転はオイラー角の版を明示する（クォータニオン版と曖昧になるため）。
        const Vector3 noRotation{ 0.0f, 0.0f, 0.0f };
        Matrix4x4 worldMatrix = MathCore::Matrix::MakeAffine(
            Vector3{ 1.0f, 1.0f, 1.0f }, noRotation, position);

        ImGuizmo::SetOrthographic(camera->IsOrthographic());

        const bool changed = ImGuizmo::Manipulate(
            &viewMatrix.m[0][0],
            &projectionMatrix.m[0][0],
            ImGuizmo::TRANSLATE,
            ImGuizmo::WORLD,
            &worldMatrix.m[0][0]);
        RememberOver();

        if (changed) {
            Vector3 translation, rotationDegrees, scale;
            ImGuizmo::DecomposeMatrixToComponents(
                &worldMatrix.m[0][0], &translation.x, &rotationDegrees.x, &scale.x);
            position = translation;
        }

        return changed;
    }

    bool Gizmo::ManipulateUI(UILayout& layout, const Vector2& referenceSize, Mode mode, const UIGizmoFrame& frame)
    {
        if (referenceSize.x <= 0.0f || referenceSize.y <= 0.0f) { return false; }

        // 2D なので平面内の操作だけに絞る（Z を触れてしまうと UI が画面から消える）
        ImGuizmo::OPERATION operation;
        switch (mode) {
        case Mode::Rotate:
            operation = ImGuizmo::ROTATE_Z;
            break;
        case Mode::Scale:
            operation = ImGuizmo::SCALE_X | ImGuizmo::SCALE_Y;
            break;
        default:
            operation = ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y;
            break;
        }

        // UI はカメラに依らないのでビューは単位行列。
        // 射影は左上原点 (0,0) → 右下 (W,H) の正射影で、UIRenderer と同じもの
        Matrix4x4 viewMatrix = MathCore::Matrix::Identity();
        Matrix4x4 projectionMatrix = MathCore::Rendering::Orthographic(
            0.0f, 0.0f, referenceSize.x, referenceSize.y, 0.0f, 100.0f);

        // ギズモの原点はピボット位置（アンカー点 + AnchoredPosition）。
        // 矩形の中心ではなくピボットに出すのは、UI の回転・拡縮の基準がそこだから
        const Vector2 anchorPoint = frame.anchorBase;
        const Vector3 translate(
            anchorPoint.x + layout.anchoredPos.x,
            anchorPoint.y + layout.anchoredPos.y,
            0.0f);

        // 矩形の実際の大きさ × 拡大をスケールとして渡す。
        // スプライトの scale と同じ扱いになり、SCALE ハンドルで矩形を伸ばせる
        const float scaleX = layout.scale.x != 0.0f ? layout.scale.x : 1.0f;
        const float scaleY = layout.scale.y != 0.0f ? layout.scale.y : 1.0f;
        Matrix4x4 worldMatrix = MathCore::Matrix::MakeAffine(
            Vector3((frame.sizeBase.x + layout.size.x) * scaleX, (frame.sizeBase.y + layout.size.y) * scaleY, 1.0f),
            Vector3(0.0f, 0.0f, layout.rotation),
            translate);
        if (frame.hasParent) {
            worldMatrix = worldMatrix * frame.parentToCanvas;
        }

        ImGuizmo::SetOrthographic(true);

        const bool changed = ImGuizmo::Manipulate(
            &viewMatrix.m[0][0],
            &projectionMatrix.m[0][0],
            operation,
            ImGuizmo::LOCAL,
            &worldMatrix.m[0][0]);
        RememberOver();

        if (!changed) { return false; }

        // 親があれば、親の座標へ戻してから分ける
        if (frame.hasParent) {
            worldMatrix = worldMatrix * MathCore::Matrix::Inverse(frame.parentToCanvas);
        }

        Vector3 newTranslation, rotationDegrees, newScale;
        ImGuizmo::DecomposeMatrixToComponents(
            &worldMatrix.m[0][0],
            &newTranslation.x,
            &rotationDegrees.x,
            &newScale.x);

        layout.anchoredPos = {
            newTranslation.x - anchorPoint.x,
            newTranslation.y - anchorPoint.y,
        };
        layout.rotation = rotationDegrees.z * kDegToRad;

        // 潰れた矩形はヒット判定もギズモも掴めなくなるので下限を設ける
        constexpr float kMinSize = 1.0f;
        layout.size = {
            (std::max)(kMinSize, newScale.x / scaleX) - frame.sizeBase.x,
            (std::max)(kMinSize, newScale.y / scaleY) - frame.sizeBase.y,
        };

        return true;
    }

    bool Gizmo::IsUsing()
    {
        return ImGuizmo::IsUsing();
    }

    bool Gizmo::IsOver()
    {
        // 前のフレームより古い状態は使わない（ギズモを描かなくなったら外れる）
        return over_ && overFrame_ >= ImGui::GetFrameCount() - 1;
    }

    void Gizmo::RememberOver()
    {
        over_ = ImGuizmo::IsOver();
        overFrame_ = ImGui::GetFrameCount();
    }
}
