#include "pch.h"
#include "ModelImportInspector.h"

#ifdef CORE_EDITOR

#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Utility/Logger/Logger.h"

#include <array>
#include <string>

namespace CoreEngine::Editor::ModelImportInspector
{
    namespace
    {
        constexpr std::array kLodModes = {
            InspectorLayout::Choice{ "", "自動（1 万三角形以上のモデルだけ作る）" },
            InspectorLayout::Choice{ "on", "作る（小さいモデルにも、形を保って作る）" },
            InspectorLayout::Choice{ "off", "作らない" },
        };
    }

    bool DrawFile(const std::filesystem::path& file)
    {
        AssetDatabase& database = AssetDatabase::GetInstance();
        const std::string path = Logger::GetInstance().PathToUtf8(file);
        const AssetInfo* const info = database.FindAssetByPath(path);
        if (!info || info->type != AssetType::Model) {
            return false;
        }
        UI::Separator();
        UI::SectionHeader("取り込み設定");

        std::string lod = database.GetImportLod(path);
        if (lod == "auto") {
            lod.clear();
        }
        ImGui::PushID("lod");
        InspectorLayout::LabelRow("LOD を作る", "遠くで使う簡略化した形（LOD1 は 25%・LOD2 は 6% の三角形）を取り込むときに作るか");
        if (InspectorLayout::ChoiceCombo("##value", kLodModes, lod)) {
            database.SetImportLod(file, lod);
        }
        ImGui::PopID();
        InspectorLayout::Hint("変えた設定は .meta に書き、次に読み込むときの変換に使います。"
            "開いているシーンのモデルは、エディタを開き直すと変わります。");
        return true;
    }
}

#endif // CORE_EDITOR
