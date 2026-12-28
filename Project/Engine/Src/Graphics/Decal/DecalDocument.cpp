#include "pch.h"
#include "DecalDocument.h"

#include "Reflection/PropertySerializer.h"

#include <algorithm>

REFLECT_DEFINE_BEGIN(CoreEngine::DecalDocument, "デカールの見た目")
    REFLECT_ASSET_REF(colorTexture, "色の画像")
    REFLECT_ASSET_REF(opacityTexture, "濃さの画像")
    REFLECT_PROPERTY(color, "色", p.type = ::CoreEngine::Reflection::PropertyType::Color,
        p.tooltip = "色の画像に掛ける。不透明度は濃さに掛かる")
    REFLECT_PROPERTY(colorStrength, "色の強さ", p.range = Range(0.0f, 1.0f),
        p.tooltip = "0 にすると、下の色を変えずに凹凸やつやだけを変える（濡れた跡など）")
    REFLECT_ASSET_REF(normalTexture, "凹凸の画像")
    REFLECT_PROPERTY(normalScale, "凹凸の深さ", p.range = Range(0.0f, 4.0f))
    REFLECT_PROPERTY(normalStrength, "凹凸の強さ", p.range = Range(0.0f, 1.0f))
    REFLECT_PROPERTY(keepNormal, "下の凹凸を残す", p.range = Range(0.0f, 1.0f),
        p.tooltip = "1 = 下の凹凸に足す（ひび・溝）。0 = 下の凹凸を消して置き換える（水たまり・ポスター）")
    REFLECT_ASSET_REF(surfaceTexture, "質感の画像")
    REFLECT_ENUM_ACCESSOR("surfaceMap", "質感の画像の並び", GetSurfaceMap, SetSurfaceMap,
        ::CoreEngine::kDecalSurfaceMapNames)
    REFLECT_PROPERTY(roughness, "粗さ", p.range = Range(0.0f, 1.0f), p.tooltip = "質感の画像が無いときの値")
    REFLECT_PROPERTY(metallic, "金属度", p.range = Range(0.0f, 1.0f), p.tooltip = "質感の画像に金属度が入っていないときの値")
    REFLECT_PROPERTY(roughnessStrength, "粗さの強さ", p.range = Range(0.0f, 1.0f))
    REFLECT_PROPERTY(metallicStrength, "金属度の強さ", p.range = Range(0.0f, 1.0f))
    REFLECT_PROPERTY(occlusionStrength, "AO の強さ", p.range = Range(0.0f, 1.0f),
        p.tooltip = "まとめの画像の赤（溝の暗さ）を掛ける")
    REFLECT_ASSET_REF(emissiveTexture, "発光の画像")
    REFLECT_PROPERTY(emissiveColor, "発光の色", p.type = ::CoreEngine::Reflection::PropertyType::Color)
    REFLECT_PROPERTY(emissiveStrength, "発光の強さ", p.range = Speed(0.05f))
    REFLECT_PROPERTY(fadeStartDegrees, "薄くなり始める角度", p.range = Range(0.0f, 90.0f, 0.5f),
        p.tooltip = "面が映す向きからこの角度より傾くと薄くなる [度]")
    REFLECT_PROPERTY(fadeEndDegrees, "消える角度", p.range = Range(0.0f, 90.0f, 0.5f))
    REFLECT_PROPERTY(columns, "絵の列の数", p.range = Range(1.0f, static_cast<float>(Self::kMaxGrid)),
        p.tooltip = "1 枚の画像に何種類かの絵を並べたときの、横の数")
    REFLECT_PROPERTY(rows, "絵の行の数", p.range = Range(1.0f, static_cast<float>(Self::kMaxGrid)))
    REFLECT_PROPERTY(placeSize, "貼るときの大きさ", p.range = Speed(0.01f),
        p.tooltip = "シーンに貼る道具とスクリプトで貼るときの、幅・高さ・奥行き [m]")
REFLECT_DEFINE_END()

namespace CoreEngine
{
    void DecalDocument::Clamp()
    {
        const auto unit = [](float& value) { value = std::clamp(value, 0.0f, 1.0f); };
        for (float* const value : { &colorStrength, &normalStrength, &keepNormal, &roughness, &metallic,
                 &roughnessStrength, &metallicStrength, &occlusionStrength }) {
            unit(*value);
        }
        normalScale = (std::max)(normalScale, 0.0f);
        emissiveStrength = (std::max)(emissiveStrength, 0.0f);
        fadeStartDegrees = std::clamp(fadeStartDegrees, 0.0f, 90.0f);
        fadeEndDegrees = std::clamp(fadeEndDegrees, 0.0f, 90.0f);
        columns = std::clamp(columns, 1, kMaxGrid);
        rows = std::clamp(rows, 1, kMaxGrid);
        placeSize = { (std::max)(placeSize.x, 0.001f), (std::max)(placeSize.y, 0.001f), (std::max)(placeSize.z, 0.001f) };
    }

    json DecalDocument::ToJson() const
    {
        json out = json::object();
        Reflection::PropertySerializer::Save(Reflection::TypeDescriptorHolder<DecalDocument>::Get(), this, out);
        out["version"] = kVersion;
        return out;
    }

    bool DecalDocument::FromJson(const json& data, DecalDocument& out)
    {
        if (!data.is_object() || data.empty()) {
            return false;
        }
        out = {};
        Reflection::PropertySerializer::Load(Reflection::TypeDescriptorHolder<DecalDocument>::Get(), &out, data);
        out.Clamp();
        return true;
    }

    bool DecalDocument::LoadFile(const std::string& path, DecalDocument& out)
    {
        return !path.empty() && FromJson(JsonManager::GetInstance().LoadJson(path), out);
    }

    bool DecalDocument::SaveFile(const std::string& path) const
    {
        return !path.empty() && JsonManager::GetInstance().SaveJson(path, ToJson());
    }
}
