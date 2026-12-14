#include "pch.h"
#include "ShaderMaterialInspector.h"

#ifdef CORE_EDITOR

#include "EngineSystem/EngineSystem.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/DragDropPayload.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/ShaderGraph/ShaderGraphAsset.h"
#include "Editor/ShaderGraph/ShaderGraphEditor.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Material/ShaderMaterial.h"
#include "Graphics/Material/ShaderMaterialLibrary.h"
#include "Graphics/Material/ShaderMaterialPipeline.h"
#include "Graphics/Material/SurfaceMaterialPipeline.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/ProjectPostEffect/ProjectPostEffect.h"
#include "Graphics/Render/Particle/ParticleRenderer.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Render/Sprite/SpriteRenderer.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Utility/Algorithm/FindIfPtr.h"
#include "Utility/File/ReadFileText.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/String/FailWith.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace CoreEngine::Editor::ShaderMaterialInspector
{
    namespace
    {
        /// @brief ピクセルシェーダの雛形
        constexpr const char* kShaderTemplate = "Engine/Templates/Shaders/SpriteMaterial.PS.hlsl.txt";

        /// @brief 雛形のシェーダに合わせた値の初め
        constexpr const char* kTemplateValues = R"({ "tint": [1.0, 1.0, 1.0, 1.0], "speed": 2.0 })";

        /// @brief 3D モデルのマテリアルのシェーダの雛形
        constexpr const char* kSurfaceShaderTemplate = "Engine/Templates/Shaders/ModelSurface.Surface.hlsl.txt";

        /// @brief 3D モデルの雛形のシェーダに合わせた値の初め
        constexpr const char* kSurfaceTemplateValues =
            R"({ "tint": [1.0, 1.0, 1.0, 1.0], "rimPower": 3.0, "rimColor": [0.0, 0.0, 0.0] })";

        /// @brief マテリアルのシェーダから値の並びを引く（組めなければ nullptr）
        /// @details プロジェクトのポストエフェクトのマテリアルなら、そのコンピュートシェーダの並びを使う
        const MaterialParamLayout* FindLayout(const ShaderMaterial& material)
        {
            EngineSystem* const engine = SceneAccess::Engine();
            if (PostEffectManager* const postEffects = engine ? engine->GetService<PostEffectManager>() : nullptr) {
                if (const ProjectPostEffect* const effect = postEffects->FindProjectEffectByMaterial(material.GetAssetPath())) {
                    return &effect->GetLayout();
                }
            }
            if (IsParticleShaderPath(material.GetShaderPath())) {
                RenderManager* const renderManager = engine ? engine->GetService<RenderManager>() : nullptr;
                auto* const particles = renderManager
                    ? renderManager->GetRendererAs<ParticleRenderer>(RenderPassType::Particle) : nullptr;
                const ParticleMaterialPipeline* const pipeline =
                    particles ? particles->GetMaterialPipeline(material.GetShaderPath()) : nullptr;
                return pipeline ? &pipeline->GetLayout() : nullptr;
            }
            if (IsSurfaceShaderPath(material.GetShaderPath())) {
                ModelManager* const models = engine ? engine->GetService<ModelManager>() : nullptr;
                SurfaceMaterialPipelineCache* const cache = models ? models->GetSurfaceMaterialPipelineCache() : nullptr;
                SurfaceMaterialPipeline* const pipeline = cache ? cache->Get(material.GetShaderPath()) : nullptr;
                return pipeline ? &pipeline->GetLayout() : nullptr;
            }
            RenderManager* const renderManager = engine ? engine->GetService<RenderManager>() : nullptr;
            auto* const sprites = renderManager
                ? renderManager->GetRendererAs<SpriteRenderer>(RenderPassType::Sprite) : nullptr;
            const ShaderMaterialPipeline* const pipeline = sprites ? sprites->GetMaterialPipeline(material) : nullptr;
            return pipeline ? &pipeline->GetLayout() : nullptr;
        }

        /// @brief マテリアルのシェーダがコンピュートシェーダ（名前が .CS.hlsl で終わる）か
        bool IsComputeMaterial(const ShaderMaterial& material)
        {
            return !material.GetShaderPath().empty()
                && ShaderGraph::IsComputeShaderPath(ProjectPaths::Resolve(material.GetShaderPath()));
        }

        /// @brief まだ画面に掛かっていないコンピュートシェーダを自分でコンパイルして、値の並びを引く（組めなければ nullptr）
        const MaterialParamLayout* FindComputeLayout(const ShaderMaterial& material)
        {
            if (!IsComputeMaterial(material)) {
                return nullptr;
            }
            const std::string& shaderPath = material.GetShaderPath();
            const std::filesystem::path shader = ProjectPaths::Resolve(shaderPath);
            std::error_code ec;
            const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(shader, ec);
            if (ec) {
                return nullptr;
            }

            struct ComputeLayout
            {
                std::filesystem::file_time_type writeTime{};
                bool built = false;
                MaterialParamLayout layout;
            };
            static std::map<std::filesystem::path, ComputeLayout> cache;
            if (const auto found = cache.find(shader); found != cache.end() && found->second.writeTime == writeTime) {
                return found->second.built ? &found->second.layout : nullptr;
            }

            static std::unique_ptr<ShaderCompiler> compiler;
            if (!compiler) {
                compiler = std::make_unique<ShaderCompiler>();
                compiler->Initialize();
            }
            ComputeLayout& entry = cache[shader];
            entry = ComputeLayout{};
            entry.writeTime = writeTime;
            Logger& log = Logger::GetInstance();
            std::string error;
            const Microsoft::WRL::ComPtr<IDxcBlob> blob =
                compiler->CompileForCooking(log.Utf8ToPath(shaderPath).generic_wstring(), L"cs_6_0", L"main", error);
            if (!blob) {
                log.Log("マテリアルのシェーダ " + shaderPath + " をコンパイルできません: " + error, LogLevel::Warn, LogCategory::Shader);
                return nullptr;
            }
            ReadMaterialParamLayout(compiler->GetDxcUtils(), blob.Get(), entry.layout, shaderPath);
            entry.built = true;
            return &entry.layout;
        }

        /// @brief シェーダーグラフが作ったシェーダの、元のグラフとプロパティの印
        struct GraphShaderInfo
        {
            std::filesystem::file_time_type writeTime{};
            std::string sourceGraph; ///< 元のグラフ（`Application/Assets/…`）
            std::vector<ShaderGraph::PropertyHint> properties;
        };

        /// @brief マテリアルのシェーダがシェーダーグラフの生成物なら、その中身を引く（違えば nullptr）
        const GraphShaderInfo* FindGraphShader(const ShaderMaterial& material)
        {
            if (material.GetShaderPath().empty()) {
                return nullptr;
            }
            const std::filesystem::path shader = ProjectPaths::Resolve(material.GetShaderPath());
            if (!ShaderGraph::IsGeneratedShaderPath(shader)) {
                return nullptr;
            }
            std::error_code ec;
            const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(shader, ec);
            if (ec) {
                return nullptr;
            }
            static std::map<std::filesystem::path, GraphShaderInfo> cache;
            GraphShaderInfo& info = cache[shader];
            if (info.writeTime != writeTime || info.sourceGraph.empty()) {
                info.writeTime = writeTime;
                info.sourceGraph = ShaderGraph::ReadSourceGraph(shader);
                info.properties = ShaderGraph::ReadPropertyHints(shader);
            }
            return info.sourceGraph.empty() ? nullptr : &info;
        }

        /// @brief シェーダーグラフのプロパティの印を名前で引く（無ければ nullptr）
        const ShaderGraph::PropertyHint* FindPropertyHint(const GraphShaderInfo* graph, const std::string& name)
        {
            if (!graph) {
                return nullptr;
            }
            return FindIfPtr(graph->properties,
                [&name](const ShaderGraph::PropertyHint& hint) { return hint.name == name; });
        }

        /// @brief 色として出す項目か
        /// @details シェーダーグラフのシェーダなら Color のプロパティ。それ以外は名前に color を含む 3〜4 成分の数。
        bool IsColorField(const MaterialParamField& field, const GraphShaderInfo* graph)
        {
            if (field.kind != MaterialParamField::Kind::Float || field.components < 3) {
                return false;
            }
            if (graph) {
                const ShaderGraph::PropertyHint* const hint = FindPropertyHint(graph, field.name);
                return hint && hint->color;
            }
            std::string lower = field.name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; });
            return lower.find("color") != std::string::npos;
        }

        /// @brief 範囲のスライダーで出す項目なら、その印（シェーダーグラフの範囲のある数 1 つ）
        const ShaderGraph::PropertyHint* FindRangeHint(const MaterialParamField& field, const GraphShaderInfo* graph)
        {
            if (field.kind != MaterialParamField::Kind::Float || field.components != 1 || field.elements != 0) {
                return nullptr;
            }
            const ShaderGraph::PropertyHint* const hint = FindPropertyHint(graph, field.name);
            return hint && hint->hasRange ? hint : nullptr;
        }

        /// @brief 値 1 つ（配列なら要素 1 つ）の欄
        /// @param range 範囲のスライダーで出すときの印（nullptr なら数の欄）
        /// @param commit 編集を終えたら true にする
        /// @return 値を変えたら true
        bool DrawValue(ShaderMaterial& material, const MaterialParamField& field, const std::string& key, bool color,
            const ShaderGraph::PropertyHint* range, bool& commit)
        {
            std::array<float, 4> numbers = { 0.0f, 0.0f, 0.0f, 0.0f };
            if (const MaterialNumbers* const current = material.FindNumbers(key)) {
                for (size_t index = 0; index < current->size() && index < numbers.size(); ++index) {
                    numbers[index] = (*current)[index];
                }
            }
            const int count = static_cast<int>(field.components);

            bool changed = false;
            ImGui::PushID(key.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (color) {
                const ImGuiColorEditFlags flags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR;
                changed = (count >= 4) ? ImGui::ColorEdit4("##value", numbers.data(), flags)
                                       : ImGui::ColorEdit3("##value", numbers.data(), flags);
                commit |= ImGui::IsItemDeactivatedAfterEdit();
            } else if (range) {
                changed = ImGui::SliderFloat("##value", numbers.data(), range->rangeMin, range->rangeMax, "%.3f",
                    ImGuiSliderFlags_AlwaysClamp);
                commit |= ImGui::IsItemDeactivatedAfterEdit();
            } else if (field.kind == MaterialParamField::Kind::Float) {
                changed = ImGui::DragScalarN("##value", ImGuiDataType_Float, numbers.data(), count, 0.01f,
                    nullptr, nullptr, "%.3f");
                commit |= ImGui::IsItemDeactivatedAfterEdit();
            } else if (field.kind == MaterialParamField::Kind::Bool) {
                for (int index = 0; index < count; ++index) {
                    ImGui::PushID(index);
                    bool value = numbers[static_cast<size_t>(index)] != 0.0f;
                    if (index > 0) {
                        UI::SameLine();
                    }
                    if (ImGui::Checkbox("##value", &value)) {
                        numbers[static_cast<size_t>(index)] = value ? 1.0f : 0.0f;
                        changed = true;
                        commit = true;
                    }
                    ImGui::PopID();
                }
            } else {
                std::array<int, 4> integers{};
                for (size_t index = 0; index < integers.size(); ++index) {
                    integers[index] = static_cast<int>(std::lround(numbers[index]));
                }
                const int minimum = 0;
                const bool isUnsigned = field.kind == MaterialParamField::Kind::Uint;
                changed = ImGui::DragScalarN("##value", ImGuiDataType_S32, integers.data(), count, 0.1f,
                    isUnsigned ? &minimum : nullptr, nullptr);
                commit |= ImGui::IsItemDeactivatedAfterEdit();
                for (size_t index = 0; index < integers.size(); ++index) {
                    numbers[index] = static_cast<float>(integers[index]);
                }
            }
            ImGui::PopID();

            if (changed) {
                material.SetNumbers(key, std::span<const float>(numbers.data(), static_cast<size_t>(count)));
            }
            return changed;
        }

        /// @brief 左にラベル・右に欄の 1 行を始める
        void BeginRow(const char* label)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableSetColumnIndex(1);
        }

        /// @brief シェーダを選ぶ欄（プロジェクトの .hlsl から選ぶ）
        /// @return 選び直したら true
        bool DrawShaderPicker(const char* id, std::string& path, const char* emptyLabel)
        {
            bool changed = false;
            ImGui::SetNextItemWidth(-FLT_MIN);
            const std::string preview = path.empty() ? std::string(emptyLabel) : path;
            if (ImGui::BeginCombo(id, preview.c_str())) {
                if (ImGui::Selectable(emptyLabel, path.empty()) && !path.empty()) {
                    path.clear();
                    changed = true;
                }
                std::vector<std::string> candidates;
                for (const AssetInfo* info : AssetDatabase::GetInstance().GetAssetsOfType(AssetType::Shader)) {
                    const std::string candidate = ToAssetPath(*info);
                    if (candidate.starts_with("Application/") && info->fullPath.extension() == ".hlsl") {
                        candidates.push_back(candidate);
                    }
                }
                std::sort(candidates.begin(), candidates.end());
                for (const std::string& candidate : candidates) {
                    if (ImGui::Selectable(candidate.c_str(), candidate == path) && candidate != path) {
                        path = candidate;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        /// @brief テクスチャ 1 枚の欄（パスを書くか Project のテクスチャを落とす）
        /// @return 変えたら true
        bool DrawTexture(ShaderMaterial& material, const std::string& name)
        {
            MaterialTexture texture;
            if (const MaterialTexture* const current = material.FindTexture(name)) {
                texture = *current;
            }

            bool changed = false;
            ImGui::PushID(name.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            std::string path = texture.path;
            if (UI::InputStringWithHint("##path", "（白）", path, ImGuiInputTextFlags_EnterReturnsTrue)) {
                texture.path = path;
                changed = true;
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const auto fileName = UI::AcceptPayload<std::string>("TEXTURE_FILE")) {
                    if (const AssetInfo* const dropped = FindAssetInfo(*fileName, AssetType::Texture)) {
                        texture.path = ToAssetPath(*dropped);
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::Checkbox("データとして読む（リニア）", &texture.linear) && !texture.path.empty()) {
                changed = true;
            }
            ImGui::PopID();

            if (changed) {
                material.SetTexture(name, texture);
            }
            return changed;
        }

        /// @brief ファイルへ書く
        bool WriteText(const std::filesystem::path& path, const std::string& text)
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << text;
            return static_cast<bool>(out);
        }
    }

    bool Draw(ShaderMaterial& material, const MaterialParamLayout* givenLayout)
    {
        bool changed = false;
        bool commit = false;

        if (ImGui::BeginTable("##shaderMaterial", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 130.0f);
            ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

            BeginRow("シェーダ");
            std::string shader = material.GetShaderPath();
            if (DrawShaderPicker("##shader", shader, "（なし）")) {
                material.SetShaderPath(shader);
                changed = commit = true;
            }

            if (!IsComputeMaterial(material)) {
                BeginRow("頂点シェーダ");
                std::string vertexShader = material.GetVertexShaderPath();
                if (DrawShaderPicker("##vertexShader", vertexShader, "（標準）")) {
                    material.SetVertexShaderPath(vertexShader);
                    changed = commit = true;
                }
            }
            ImGui::EndTable();
        }

        const MaterialParamLayout* layout = givenLayout ? givenLayout : FindLayout(material);
        if (!layout && IsComputeMaterial(material)) {
            layout = FindComputeLayout(material);
            InspectorLayout::Hint("ポストエフェクトのシェーダです。Project.json の postEffects に入れると画面に掛かります。");
        }

        const GraphShaderInfo* const graph = FindGraphShader(material);
        if (graph) {
            if (ImGui::Button("シェーダーグラフを開く")) {
                ShaderGraph::ShaderGraphEditor::Get().Open(ProjectPaths::Resolve(graph->sourceGraph));
            }
            UI::SameLine();
            InspectorLayout::Hint(graph->sourceGraph.c_str());
        }

        if (material.GetShaderPath().empty()) {
            InspectorLayout::Hint("シェーダを選ぶと、シェーダの値（register(b0) の定数バッファ）の欄が出ます。");
        } else if (layout) {
            if (!layout->fields.empty() || !layout->textures.empty()) {
                UI::SectionHeader("値");
            }
            if (ImGui::BeginTable("##shaderMaterialValues", 2, ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 130.0f);
                ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
                for (const MaterialParamField& field : layout->fields) {
                    const bool color = IsColorField(field, graph);
                    if (field.elements == 0) {
                        BeginRow(field.name.c_str());
                        changed |= DrawValue(material, field, field.name, color, FindRangeHint(field, graph), commit);
                        continue;
                    }
                    for (uint32_t index = 0; index < field.elements; ++index) {
                        const std::string key = field.name + "[" + std::to_string(index) + "]";
                        BeginRow(key.c_str());
                        changed |= DrawValue(material, field, key, color, nullptr, commit);
                    }
                }
                for (const std::string& name : layout->textures) {
                    BeginRow(name.c_str());
                    if (DrawTexture(material, name)) {
                        changed = commit = true;
                    }
                }
                ImGui::EndTable();
            }
        } else {
            InspectorLayout::Hint("シェーダをコンパイルできません。コンソールのエラーを見てください。");
        }

        if (commit) {
            material.Save();
        }
        return changed;
    }

    bool DrawFile(const std::filesystem::path& file)
    {
        if (file.extension() != ".mat") {
            return false;
        }
        const std::string assetPath = Logger::GetInstance().PathToUtf8(ProjectPaths::MakeRelative(file));
        const std::shared_ptr<ShaderMaterial> material = ShaderMaterialLibrary::GetInstance().Get(assetPath);
        UI::Separator();
        UI::SectionHeader("マテリアル");
        if (!material) {
            InspectorLayout::Hint("マテリアルとして読めません（JSON を確かめてください）。");
            return true;
        }
        Draw(*material);
        return true;
    }

    bool Create(const std::filesystem::path& folder, const std::string& name, MaterialTarget target, bool withShader,
        std::filesystem::path* created, std::string* error)
    {
        if (name.empty() || name.find_first_of("\\/:*?\"<>|.") != std::string::npos) {
            return FailWith(error, "名前に使えない文字があります（\\ / : * ? \" < > | . は使えません）。");
        }
        const std::filesystem::path base =
            folder.is_absolute() ? folder : ProjectPaths::Resolve(Logger::GetInstance().PathToUtf8(folder));
        std::error_code ignored;
        std::filesystem::create_directories(base, ignored);

        const std::filesystem::path materialPath = base / Logger::GetInstance().Utf8ToPath(name + ".mat");
        const bool forModel = target == MaterialTarget::Model;
        const std::filesystem::path shaderPath =
            base / Logger::GetInstance().Utf8ToPath(name + (forModel ? ".Surface.hlsl" : ".PS.hlsl"));
        const char* const shaderTemplate = forModel ? kSurfaceShaderTemplate : kShaderTemplate;
        if (std::filesystem::exists(materialPath)) {
            return FailWith(error, "同じ名前のマテリアルがあります。");
        }
        if (withShader && std::filesystem::exists(shaderPath)) {
            return FailWith(error, "同じ名前のシェーダがあります。");
        }

        json root = json::object();
        root["shader"] = nullptr;
        root["values"] = json::object();
        root["textures"] = json::object();
        if (withShader) {
            const std::string shaderText = ReadFileText(ProjectPaths::Resolve(shaderTemplate));
            if (shaderText.empty()) {
                return FailWith(error, std::string("シェーダの雛形が見つかりません（") + shaderTemplate + "）。");
            }
            if (!WriteText(shaderPath, shaderText)) {
                return FailWith(error, "シェーダを書けません。");
            }
            AssetDatabase::GetInstance().ImportAsset(shaderPath);
            root["shader"] = AssetPathToJson(Logger::GetInstance().PathToUtf8(ProjectPaths::MakeRelative(shaderPath)));
            root["values"] = json::parse(forModel ? kSurfaceTemplateValues : kTemplateValues);
        }
        if (!WriteText(materialPath, JsonManager::ToFileText(root))) {
            return FailWith(error, "マテリアルを書けません。");
        }
        AssetDatabase::GetInstance().ImportAsset(materialPath);

        if (created) {
            *created = materialPath;
        }
        return true;
    }
}

#endif // CORE_EDITOR
