#include "pch.h"
#include "Particle/Vfx/VisualEffectDocument.h"

#include "Particle/Emitter/CpuEmitter.h"
#include "Particle/Emitter/GpuEmitter.h"
#include "Graphics/Light/Light.h"
#include "Reflection/PropertySerializer.h"

#include <algorithm>
#include <array>

namespace CoreEngine
{
    namespace
    {
        constexpr float kDegToRad = MathCore::Constants::kDegToRad;

        /// @brief 計算する所の名前
        const char* BackendName(ParticleBackend backend)
        {
            return backend == ParticleBackend::GPU ? "gpu" : "cpu";
        }

        ParticleBackend ParseBackend(const std::string& name)
        {
            return name == "gpu" ? ParticleBackend::GPU : ParticleBackend::CPU;
        }

        /// @brief 出来事の種類の JSON の名前（ParticleEventTrigger の並び）
        constexpr std::array<const char*, 2> kEventTriggerKeys = { "death", "floor" };

        ParticleEventTrigger ParseEventTrigger(const std::string& key)
        {
            return key == kEventTriggerKeys[1] ? ParticleEventTrigger::FloorHit : ParticleEventTrigger::Death;
        }

        json EventsToJson(const std::vector<ParticleEventDesc>& events)
        {
            json out = json::array();
            for (const ParticleEventDesc& event : events) {
                out.push_back({
                    { "on", kEventTriggerKeys[static_cast<size_t>(event.on)] },
                    { "emitter", event.emitter },
                    { "count", event.count },
                    { "inheritVelocity", event.inheritVelocity },
                });
            }
            return out;
        }

        std::vector<ParticleEventDesc> JsonToEvents(const json& node)
        {
            std::vector<ParticleEventDesc> events;
            if (!node.is_array()) {
                return events;
            }
            for (const json& item : node) {
                if (events.size() >= VisualEffectDocument::kMaxEvents) {
                    break;
                }
                if (!item.is_object()) {
                    continue;
                }
                ParticleEventDesc event;
                event.on = ParseEventTrigger(JsonManager::SafeGet(item, "on", std::string()));
                event.emitter = JsonManager::SafeGet(item, "emitter", std::string());
                event.count = static_cast<uint32_t>(std::clamp(JsonManager::SafeGet(item, "count", 1), 0,
                    static_cast<int>(VisualEffectDocument::kMaxEventCount)));
                event.inheritVelocity = JsonManager::SafeGet(item, "inheritVelocity", 0.0f);
                events.push_back(std::move(event));
            }
            return events;
        }

        json Vector3ToJson(const Vector3& v)
        {
            return json::array({ v.x, v.y, v.z });
        }

        Vector3 JsonToVector3(const json& node, const Vector3& fallback)
        {
            if (!node.is_array() || node.size() != 3) {
                return fallback;
            }
            return { node[0].get<float>(), node[1].get<float>(), node[2].get<float>() };
        }

        void ReadAssetRef(const json& parent, const char* key, Reflection::AssetRefValue& out)
        {
            if (const auto it = parent.find(key); it != parent.end()) {
                Reflection::PropertySerializer::JsonToAssetRef(*it, out);
            }
        }

        json WriteAssetRef(const Reflection::AssetRefValue& value)
        {
            if (value.guid.empty() && value.path.empty()) {
                return json{ { "guid", "" }, { "path", "" } };
            }
            return Reflection::PropertySerializer::AssetRefToJson(value);
        }

        /// @brief 光の強さの曲線の点の数の上限
        constexpr size_t kMaxTrackCurveKeys = 16;

        json CurveToJson(const std::vector<Vector2>& keys)
        {
            json out = json::array();
            for (const Vector2& key : keys) {
                out.push_back(json::array({ key.x, key.y }));
            }
            return out;
        }

        /// @brief 曲線の点を読む（x は 0〜1 に収めて x の順に並べる。点が無ければ fallback）
        std::vector<Vector2> JsonToCurve(const json& node, const std::vector<Vector2>& fallback)
        {
            std::vector<Vector2> keys;
            if (node.is_array()) {
                for (const json& item : node) {
                    if (keys.size() >= kMaxTrackCurveKeys) {
                        break;
                    }
                    if (item.is_array() && item.size() == 2 && item[0].is_number() && item[1].is_number()) {
                        keys.push_back({ std::clamp(item[0].get<float>(), 0.0f, 1.0f), item[1].get<float>() });
                    }
                }
            }
            if (keys.empty()) {
                return fallback;
            }
            std::sort(keys.begin(), keys.end(), [](const Vector2& a, const Vector2& b) { return a.x < b.x; });
            return keys;
        }

        json TrackEventToJson(const VisualEffectTrackEvent& event)
        {
            json out = {
                { "time", event.time },
                { "type", kVisualEffectTrackTypeKeys[static_cast<size_t>(event.type)] },
            };
            switch (event.type) {
            case VisualEffectTrackType::Sound:
                out["clip"] = WriteAssetRef(event.clip);
                out["volume"] = event.volume;
                out["pitch"] = event.pitch;
                out["minDistance"] = event.minDistance;
                out["maxDistance"] = event.maxDistance;
                break;
            case VisualEffectTrackType::Shake:
                out["strength"] = event.strength;
                out["duration"] = event.duration;
                out["radius"] = event.radius;
                break;
            case VisualEffectTrackType::Light:
                out["color"] = Vector3ToJson(event.color);
                out["intensity"] = event.intensity;
                out["range"] = event.range;
                out["duration"] = event.duration;
                out["offset"] = Vector3ToJson(event.offset);
                out["curve"] = CurveToJson(event.curve);
                break;
            }
            return out;
        }

        std::vector<VisualEffectTrackEvent> JsonToTrack(const json& node)
        {
            std::vector<VisualEffectTrackEvent> track;
            if (!node.is_array()) {
                return track;
            }
            for (const json& item : node) {
                if (track.size() >= VisualEffectDocument::kMaxTrackEvents) {
                    break;
                }
                if (!item.is_object()) {
                    continue;
                }
                const std::string type = JsonManager::SafeGet(item, "type", std::string());
                const auto found = std::find_if(kVisualEffectTrackTypeKeys.begin(), kVisualEffectTrackTypeKeys.end(),
                    [&](const char* key) { return type == key; });
                if (found == kVisualEffectTrackTypeKeys.end()) {
                    continue;
                }
                VisualEffectTrackEvent event;
                event.type = static_cast<VisualEffectTrackType>(found - kVisualEffectTrackTypeKeys.begin());
                event.time = (std::max)(JsonManager::SafeGet(item, "time", 0.0f), 0.0f);
                ReadAssetRef(item, "clip", event.clip);
                event.volume = std::clamp(JsonManager::SafeGet(item, "volume", event.volume), 0.0f, 1.0f);
                event.pitch = std::clamp(JsonManager::SafeGet(item, "pitch", event.pitch), 0.1f, 4.0f);
                event.minDistance = (std::max)(JsonManager::SafeGet(item, "minDistance", event.minDistance), 0.0f);
                event.maxDistance = (std::max)(JsonManager::SafeGet(item, "maxDistance", event.maxDistance), event.minDistance);
                event.strength = (std::max)(JsonManager::SafeGet(item, "strength", event.strength), 0.0f);
                event.radius = (std::max)(JsonManager::SafeGet(item, "radius", event.radius), 0.0f);
                if (const auto color = item.find("color"); color != item.end()) {
                    event.color = JsonToVector3(*color, event.color);
                }
                event.intensity = (std::max)(JsonManager::SafeGet(item, "intensity", event.intensity), 0.0f);
                event.range = (std::max)(JsonManager::SafeGet(item, "range", event.range), 0.01f);
                if (const auto offset = item.find("offset"); offset != item.end()) {
                    event.offset = JsonToVector3(*offset, event.offset);
                }
                if (const auto curve = item.find("curve"); curve != item.end()) {
                    event.curve = JsonToCurve(*curve, event.curve);
                }
                event.duration = (std::max)(JsonManager::SafeGet(item, "duration", event.duration), 0.01f);
                track.push_back(std::move(event));
            }
            return track;
        }
    }

    Matrix4x4 VisualEffectEmitterDesc::MakeOffsetMatrix() const
    {
        return MathCore::Matrix::MakeAffine(
            Vector3{ 1.0f, 1.0f, 1.0f },
            Vector3{ offsetRotation.x * kDegToRad, offsetRotation.y * kDegToRad, offsetRotation.z * kDegToRad },
            offsetPosition);
    }

    bool VisualEffectDocument::FromJson(const json& data, VisualEffectDocument& out)
    {
        if (!data.is_object()) {
            return false;
        }

        VisualEffectDocument document;
        document.duration = (std::max)(JsonManager::SafeGet(data, "duration", document.duration), 0.0f);
        document.loop = JsonManager::SafeGet(data, "loop", document.loop);

        if (const auto it = data.find("emitters"); it != data.end() && it->is_array()) {
            for (const json& item : *it) {
                if (document.emitters.size() >= kMaxEmitters) {
                    break;
                }
                if (!item.is_object()) {
                    continue;
                }
                VisualEffectEmitterDesc desc;
                desc.name = JsonManager::SafeGet(item, "name", std::string());
                desc.enabled = JsonManager::SafeGet(item, "enabled", true);
                desc.backend = ParseBackend(JsonManager::SafeGet(item, "backend", std::string("cpu")));
                desc.start = (std::max)(JsonManager::SafeGet(item, "start", 0.0f), 0.0f);
                if (const auto offset = item.find("offset"); offset != item.end() && offset->is_object()) {
                    desc.offsetPosition = JsonToVector3(offset->value("position", json()), desc.offsetPosition);
                    desc.offsetRotation = JsonToVector3(offset->value("rotation", json()), desc.offsetRotation);
                }
                if (const auto modules = item.find("modules"); modules != item.end() && modules->is_object()) {
                    desc.modules = *modules;
                }
                if (const auto render = item.find("render"); render != item.end() && render->is_object()) {
                    ReadAssetRef(*render, "texture", desc.texture);
                    ReadAssetRef(*render, "model", desc.model);
                    ReadAssetRef(*render, "material", desc.material);
                    const int blend = JsonManager::SafeGet(*render, "blendMode", static_cast<int>(desc.blendMode));
                    if (blend >= 0 && blend < static_cast<int>(kBlendModeCount)) {
                        desc.blendMode = static_cast<BlendMode>(blend);
                    }
                    const int billboard = JsonManager::SafeGet(*render, "billboard", static_cast<int>(desc.billboard));
                    if (billboard >= 0 && billboard <= static_cast<int>(BillboardType::VelocityAligned)) {
                        desc.billboard = static_cast<BillboardType>(billboard);
                    }
                    from_json(*render, desc.draw);
                }
                desc.eventOnly = JsonManager::SafeGet(item, "eventOnly", false);
                if (const auto events = item.find("events"); events != item.end()) {
                    desc.events = JsonToEvents(*events);
                }
                document.emitters.push_back(std::move(desc));
            }
        }

        if (const auto it = data.find("track"); it != data.end()) {
            document.track = JsonToTrack(*it);
            // Ver 1 の光の強さを、画面の明るさが同じになる値へ直す
            if (JsonManager::SafeGet(data, "version", 1) < 2) {
                for (VisualEffectTrackEvent& event : document.track) {
                    event.intensity = LightUnits::FromLegacyIntensity(event.intensity);
                }
            }
        }

        out = std::move(document);
        return true;
    }

    json VisualEffectDocument::ToJson() const
    {
        json emitterArray = json::array();
        for (const VisualEffectEmitterDesc& desc : emitters) {
            json render = {
                { "texture", WriteAssetRef(desc.texture) },
                { "model", WriteAssetRef(desc.model) },
                { "material", WriteAssetRef(desc.material) },
                { "blendMode", static_cast<int>(desc.blendMode) },
                { "billboard", static_cast<int>(desc.billboard) },
            };
            render.update(json(desc.draw));
            emitterArray.push_back({
                { "name", desc.name },
                { "enabled", desc.enabled },
                { "backend", BackendName(desc.backend) },
                { "start", desc.start },
                { "offset", {
                    { "position", Vector3ToJson(desc.offsetPosition) },
                    { "rotation", Vector3ToJson(desc.offsetRotation) },
                } },
                { "modules", desc.modules },
                { "render", std::move(render) },
                { "eventOnly", desc.eventOnly },
                { "events", EventsToJson(desc.events) },
            });
        }

        json trackArray = json::array();
        for (const VisualEffectTrackEvent& event : track) {
            trackArray.push_back(TrackEventToJson(event));
        }

        return json{
            { "version", kVersion },
            { "duration", duration },
            { "loop", loop },
            { "emitters", std::move(emitterArray) },
            { "track", std::move(trackArray) },
        };
    }

    bool VisualEffectDocument::LoadFile(const std::string& path, VisualEffectDocument& out)
    {
        if (path.empty()) {
            return false;
        }
        const json data = JsonManager::GetInstance().LoadJson(path);
        return FromJson(data, out);
    }

    bool VisualEffectDocument::SaveFile(const std::string& path) const
    {
        return !path.empty() && JsonManager::GetInstance().SaveJson(path, ToJson());
    }

    std::unique_ptr<EmitterBase> CreateEmitter(const VisualEffectEmitterDesc& desc)
    {
        std::unique_ptr<EmitterBase> emitter;
        if (desc.backend == ParticleBackend::GPU) {
            emitter = std::make_unique<GpuEmitter>();
        } else {
            auto cpu = std::make_unique<CpuEmitter>();
            cpu->SetModelAsset(desc.model);
            cpu->SetEventOnly(desc.eventOnly);
            emitter = std::move(cpu);
        }
        emitter->LoadModulesFromJson(desc.modules);
        emitter->SetTextureAsset(desc.texture);
        emitter->SetMaterialAsset(desc.material);
        emitter->SetBlendMode(desc.blendMode);
        emitter->SetBillboardType(desc.billboard);
        emitter->SetDrawSettings(desc.draw);
        return emitter;
    }

    void CaptureEmitter(EmitterBase& emitter, VisualEffectEmitterDesc& desc)
    {
        desc.modules = json::object();
        emitter.SaveModulesToJson(desc.modules);
        desc.backend = emitter.GetBackend();
        desc.texture = emitter.GetTextureAsset();
        desc.material = emitter.GetMaterialAsset();
        if (emitter.GetBackend() == ParticleBackend::CPU) {
            desc.model = static_cast<CpuEmitter&>(emitter).GetModelAsset();
        }
        desc.blendMode = emitter.GetBlendMode();
        desc.billboard = emitter.GetBillboardType();
        desc.draw = emitter.GetDrawSettings();
    }
}
