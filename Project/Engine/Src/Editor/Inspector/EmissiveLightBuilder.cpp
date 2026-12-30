#include "pch.h"
#include "Editor/Inspector/EmissiveLightBuilder.h"

#ifdef CORE_EDITOR

#include "Camera/Camera.h"
#include "Camera/CameraManager.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/ObjectEditing.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/Component/Light/LightComponent.h"
#include "GameObject/Component/Render/MaterialComponent.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelResource.h"
#include "Math/MathCore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace CoreEngine::Editor::EmissiveLightBuilder
{
    namespace
    {
        constexpr float kMinEmission = 1.0e-3f;     ///< これより暗い発光は光らないとみなす
        constexpr float kPlateThickness = 0.35f;    ///< 厚みが、2 番目に長い辺のこの割合より薄ければ板とみなす
        constexpr float kTubeLength = 3.0f;         ///< 長さが、太さのこの倍より長ければ管とみなす
        constexpr float kFacingShare = 0.3f;        ///< 面の法線の平均がこれより長ければ、その向きを表とみなす
        constexpr float kSurfaceGap = 0.01f;        ///< 発光面を板の表から離す距離 [m]
        constexpr float kFaintLight = 2.0e-3f;      ///< 届く距離の端での明るさ（シェーダー単位の照度）
        constexpr float kPictureEdge = 0.05f;       ///< 絵の端がこの割合まで写っていれば、絵の全体とみなす

        /// @brief 光っている材質 1 つ分の面
        struct Surface
        {
            Vector3 emission{};      ///< 発光の色 × 強さ（シェーダー単位の輝度。発光の絵は掛けていない）
            std::string picture;     ///< 発光の絵（無ければ空）
            float brightness = 0.0f; ///< 面積 × 明るさ
            Vector3 facing{};        ///< 法線の平均（ワールド。表裏のある閉じた形なら 0 に近い）
            std::vector<uint32_t> vertices;
        };

        /// @brief 面に合わせたライト
        struct Fit
        {
            Light light;
            Matrix4x4 world{};     ///< 置く場所と向き（+Z = 光の向き）
            std::string picture;   ///< 発光面に貼る絵（貼らないなら空）
            std::string partial;   ///< 一部だけを使っている絵（平均の色だけを使う）
        };

        float Peak(const Vector3& color) { return (std::max)({ color.x, color.y, color.z }); }

        /// @brief 材質ごとに光っている面を集め、いちばん明るく見える物を返す（光っていなければ nullopt）
        std::optional<Surface> FindBrightestSurface(const Model& model, const Matrix4x4& world)
        {
            const ModelData& data = model.GetModelResource()->GetModelData();
            std::vector<Surface> surfaces(model.GetMaterialCount());
            for (const SubMeshData& part : data.subMeshes) {
                if (part.materialIndex >= surfaces.size()) {
                    continue;
                }
                Surface& surface = surfaces[part.materialIndex];
                surface.emission = model.GetMaterial(part.materialIndex)->GetEmissiveFactor();
                if (Peak(surface.emission) < kMinEmission) {
                    continue;
                }
                if (part.materialIndex < data.materials.size()) {
                    surface.picture = data.materials[part.materialIndex].emissiveTexture;
                }
                for (uint32_t i = part.startIndex; i + 2 < part.startIndex + part.indexCount; i += 3) {
                    std::array<Vector3, 3> corners;
                    Vector3 normal{};
                    for (uint32_t k = 0; k < 3; ++k) {
                        const uint32_t index = static_cast<uint32_t>(data.indices[i + k]);
                        const VertexData& vertex = data.vertices[index];
                        corners[k] = MathCore::CoordinateTransform::TransformCoord(
                            Vector3{ vertex.position.x, vertex.position.y, vertex.position.z }, world);
                        normal += MathCore::CoordinateTransform::TransformNormal(vertex.normal, world);
                        surface.vertices.push_back(index);
                    }
                    const float area = 0.5f * Length(Cross(corners[1] - corners[0], corners[2] - corners[0]));
                    surface.brightness += area * Peak(surface.emission);
                    if (Length(normal) > 1.0e-6f) {
                        surface.facing += Normalize(normal) * (area * Peak(surface.emission));
                    }
                }
            }
            const auto best = std::max_element(surfaces.begin(), surfaces.end(),
                [](const Surface& a, const Surface& b) { return a.brightness < b.brightness; });
            if (best == surfaces.end() || best->brightness <= 0.0f) {
                return std::nullopt;
            }
            best->facing = best->facing * (1.0f / best->brightness);
            return std::move(*best);
        }

        Matrix4x4 MakeAxes(const Vector3& x, const Vector3& y, const Vector3& z, const Vector3& position)
        {
            const Vector3 rows[] = { x, y, z, position };
            Matrix4x4 matrix{};
            for (int row = 0; row < 4; ++row) {
                matrix.m[row][0] = rows[row].x;
                matrix.m[row][1] = rows[row].y;
                matrix.m[row][2] = rows[row].z;
                matrix.m[row][3] = row == 3 ? 1.0f : 0.0f;
            }
            return matrix;
        }

        /// @brief 光が kFaintLight まで弱くなる距離 [m]
        float ReachOf(float brightness)
        {
            return std::clamp(std::sqrt(brightness / kFaintLight), 2.0f, 100.0f);
        }

        /// @brief 面を箱で囲み、薄ければ発光面・長ければ光る管・ほかは光る球を合わせる
        Fit FitLight(const Model& model, const Surface& surface, const Matrix4x4& world, bool twoSided, const Vector3& viewPosition)
        {
            const std::vector<VertexData>& vertices = model.GetModelResource()->GetModelData().vertices;
            Vector3 low{ 1.0e30f, 1.0e30f, 1.0e30f };
            Vector3 high = low * -1.0f;
            Vector2 uvLow{ 1.0e30f, 1.0e30f };
            Vector2 uvHigh{ -1.0e30f, -1.0e30f };
            for (const uint32_t index : surface.vertices) {
                const VertexData& vertex = vertices[index];
                low = { (std::min)(low.x, vertex.position.x), (std::min)(low.y, vertex.position.y), (std::min)(low.z, vertex.position.z) };
                high = { (std::max)(high.x, vertex.position.x), (std::max)(high.y, vertex.position.y), (std::max)(high.z, vertex.position.z) };
                uvLow = { (std::min)(uvLow.x, vertex.texcoord.x), (std::min)(uvLow.y, vertex.texcoord.y) };
                uvHigh = { (std::max)(uvHigh.x, vertex.texcoord.x), (std::max)(uvHigh.y, vertex.texcoord.y) };
            }
            const Vector3 center = MathCore::CoordinateTransform::TransformCoord((low + high) * 0.5f, world);

            /// 箱の辺（ワールドの向きと長さ）
            struct Edge { Vector3 axis; float length; };
            const Vector3 size = high - low;
            std::array<Edge, 3> edges{ {
                { MathCore::CoordinateTransform::TransformNormal({ 1.0f, 0.0f, 0.0f }, world), size.x },
                { MathCore::CoordinateTransform::TransformNormal({ 0.0f, 1.0f, 0.0f }, world), size.y },
                { MathCore::CoordinateTransform::TransformNormal({ 0.0f, 0.0f, 1.0f }, world), size.z },
            } };
            for (Edge& edge : edges) {
                const float scale = (std::max)(Length(edge.axis), 1.0e-6f);
                edge.length *= scale;
                edge.axis = edge.axis * (1.0f / scale);
            }
            std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.length > b.length; });

            Fit fit;
            const float radiance = Peak(surface.emission);
            fit.light.color = surface.emission * (1.0f / radiance);
            fit.light.intensity = radiance / LightUnits::kShaderUnitsPerLux;

            if (edges[2].length >= edges[1].length * kPlateThickness) {
                // 球か管：物の外側の角までは影を落とさせない
                const bool tube = edges[0].length > edges[1].length * kTubeLength;
                const float across = edges[1].length * edges[1].length + edges[2].length * edges[2].length;
                fit.light.type = LightType::Point;
                fit.light.intensityUnit = LightIntensityUnit::Nit;
                fit.light.sourceRadius = tube ? (edges[1].length + edges[2].length) * 0.25f
                    : (edges[0].length + edges[1].length + edges[2].length) / 6.0f;
                fit.light.sourceLength = tube ? edges[0].length : 0.0f;
                fit.light.shadowStart = 0.5f * std::sqrt(across + (tube ? 0.0f : edges[0].length * edges[0].length));
                fit.light.range = ReachOf(radiance * (tube
                    ? 2.0f * fit.light.sourceRadius * fit.light.sourceLength
                    : 3.14159265f * fit.light.sourceRadius * fit.light.sourceRadius));
                fit.world = MakeAxes(edges[0].axis, Cross(edges[2].axis, edges[0].axis), edges[2].axis, center);
                fit.partial = surface.picture;
                return fit;
            }

            // 板：法線がそろっていればその向き、両面か閉じた形なら見ている側へ光を出す
            Vector3 normal = edges[2].axis;
            const Vector3 front = twoSided || Length(surface.facing) < kFacingShare ? viewPosition - center : surface.facing;
            if (Dot(normal, front) < 0.0f) {
                normal = -normal;
            }

            // 絵の上（v の減る向き）を発光面の上にする
            const Vector2 uvCenter{ (uvLow.x + uvHigh.x) * 0.5f, (uvLow.y + uvHigh.y) * 0.5f };
            std::array<float, 2> rise{};
            for (const uint32_t index : surface.vertices) {
                const VertexData& vertex = vertices[index];
                const Vector3 offset = MathCore::CoordinateTransform::TransformCoord(
                    Vector3{ vertex.position.x, vertex.position.y, vertex.position.z }, world) - center;
                for (size_t k = 0; k < rise.size(); ++k) {
                    rise[k] += Dot(offset, edges[k].axis) * (uvCenter.y - vertex.texcoord.y) / (std::max)(edges[k].length, 1.0e-6f);
                }
            }
            size_t vertical = std::abs(rise[0]) > std::abs(rise[1]) ? 0 : 1;
            float direction = rise[vertical];
            const bool usesWholePicture = uvLow.x <= kPictureEdge && uvLow.y <= kPictureEdge
                && uvHigh.x >= 1.0f - kPictureEdge && uvHigh.y >= 1.0f - kPictureEdge
                && uvHigh.x <= 1.0f + kPictureEdge && uvHigh.y <= 1.0f + kPictureEdge;
            if (surface.picture.empty() || !usesWholePicture) {
                vertical = std::abs(edges[0].axis.y) > std::abs(edges[1].axis.y) ? 0 : 1;
                direction = edges[vertical].axis.y;
            }
            const Vector3 up = edges[vertical].axis * (direction < 0.0f ? -1.0f : 1.0f);

            fit.light.type = LightType::Area;
            fit.light.areaWidth = edges[1 - vertical].length;
            fit.light.areaHeight = edges[vertical].length;
            fit.light.range = ReachOf(radiance * fit.light.areaWidth * fit.light.areaHeight);
            fit.world = MakeAxes(Cross(up, normal), up, normal, center + normal * (edges[2].length * 0.5f + kSurfaceGap));
            (usesWholePicture ? fit.picture : fit.partial) = surface.picture;
            return fit;
        }

        /// @brief 面に合わせたライトを子に作って選び、光る面が照り返しと反射で二重に照らさないようにする
        void CreateLight(GameObject& object, MeshRendererComponent& mesh, const Fit& fit)
        {
            ObjectEditing::Context context;
            context.manager = SceneAccess::Objects();
            context.beforeDestroy = [](const GameObject& target) { SceneAccess::Deselect(target); };
            BatchScope batch(object.GetName() + " の光る面からライトを作る");
            GameObject* const created = ObjectEditing::CreateLight(context, object, object.GetName() + " の光", fit.world,
                [&fit](LightComponent& component) {
                    Light& light = component.Get();
                    light = fit.light;
                    component.SetIntensity(fit.light.intensity);
                    component.SetAlignToRotation(true);
                    if (!fit.picture.empty()) {
                        component.SetPictureAsset(Reflection::AssetRefValue{ std::string(), fit.picture });
                    }
                });
            if (!created) {
                return;
            }
            if (mesh.GetVisibleInReflections() != RTVisibility::Off) {
                const RTVisibility before = mesh.GetVisibleInReflections();
                mesh.SetVisibleInReflections(RTVisibility::Off);
                EditorCommandStack::Get().Push(MakeComponentValueCommand(object.GetName() + " の反射・屈折に映るを変える",
                    ComponentHandle::Of(mesh), before, RTVisibility::Off, [](IComponent& target, RTVisibility value) {
                        static_cast<MeshRendererComponent&>(target).SetVisibleInReflections(value);
                    }));
            }
            if (SceneDebugEditor* const editor = SceneAccess::SceneEditor()) {
                editor->SelectObject(created);
            }
        }
    }

    void DrawSection(MaterialComponent& material)
    {
        GameObject* const object = material.GetOwner();
        MeshRendererComponent* const mesh = object ? object->GetComponent<MeshRendererComponent>() : nullptr;
        const TransformComponent* const transform = object ? object->GetComponent<TransformComponent>() : nullptr;
        if (!mesh || !transform || !mesh->HasModel() || !mesh->GetModel()->GetModelResource()) {
            return;
        }
        const Model& model = *mesh->GetModel();
        bool emissive = false;
        for (size_t i = 0; i < model.GetMaterialCount(); ++i) {
            emissive |= Peak(model.GetMaterial(i)->GetEmissiveFactor()) >= kMinEmission;
        }
        if (!emissive) {
            return;
        }

        UI::Separator();
        const SceneDebugEditor* const editor = SceneAccess::SceneEditor();
        ImGui::BeginDisabled(!SceneAccess::Objects() || (editor && editor->IsInPrefabMode()));
        const bool pressed = ImGui::Button("この形のライトを作る");
        ImGui::EndDisabled();
        UI::Tooltip("光っている面と同じ形・色・明るさのライトを子に作る。板なら発光面、細長ければ光る管、ほかは光る球になる。\n"
            "同じ光を二重に数えないように、この物の「反射・屈折に映る」を「映らない」にする。");
        UI::Hint("光る材質だけでは、まわりを影つきで照らさない");
        if (!pressed) {
            return;
        }

        const Matrix4x4 world = transform->Get().GetWorldMatrix();
        const std::optional<Surface> surface = FindBrightestSurface(model, world);
        if (!surface) {
            return;
        }
        const CameraManager* const cameras = editor ? editor->GetCameraManager() : nullptr;
        const Camera* const camera = cameras ? cameras->GetViewCamera() : nullptr;
        Fit fit = FitLight(model, *surface, world, material.IsTwoSided(),
            camera ? camera->GetPosition() : Vector3{ 0.0f, 0.0f, 0.0f });
        if (LightManager* const lights = FindService<LightManager>(material); lights && !fit.partial.empty()) {
            LightEmissionLibrary& emissions = lights->GetEmissions();
            if (const LightEmissionLibrary::Picture* const picture = emissions.GetPicture(emissions.FindOrLoadPicture(fit.partial))) {
                const Vector3& average = picture->average;
                const Vector3 color{ fit.light.color.x * average.x, fit.light.color.y * average.y, fit.light.color.z * average.z };
                const float peak = (std::max)(Peak(color), 1.0e-3f);
                fit.light.color = color * (1.0f / peak);
                fit.light.intensity *= peak;
            }
        }
        CreateLight(*object, *mesh, fit);
    }
}

#endif // CORE_EDITOR
