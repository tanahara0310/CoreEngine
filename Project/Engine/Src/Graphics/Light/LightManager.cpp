#include "pch.h"
#include "LightManager.h"

#include "Graphics/Light/LightPhotometry.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Math/MathCore.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace CoreEngine
{
    namespace
    {
        constexpr float kDegToRad = MathCore::Constants::kDegToRad;

    /// @brief ライト種別のログ表示名
        const char* GetLightTypeName(LightType type)
        {
            switch (type) {
            case LightType::Directional: return "Directional";
            case LightType::Point:       return "Point";
            case LightType::Spot:        return "Spot";
            case LightType::Area:        return "Area";
            }
            return "Unknown";
        }

        /// @brief 点光源・スポット・エリアの値を、GPU の表の 1 行にする（光らないライトは使わない行にする）
        LocalLightData MakeLocalLightData(
            const Light& light, const LightEmissionLibrary& emissions, const DescriptorAllocator& descriptors)
        {
            LocalLightData gpu{};
            if (!light.enabled || light.intensity <= 0.0f || light.range <= 0.0f) {
                return gpu;
            }
            gpu.position = light.position;
            gpu.range = light.range;
            gpu.flags = static_cast<uint32_t>(light.type) | (light.castShadows ? LocalLightData::kCastsShadowFlag : 0u);
            const float shadowStart = (std::max)(light.shadowStart, 0.0f) * 1000.0f;
            gpu.flags |= static_cast<uint32_t>((std::min)(shadowStart, static_cast<float>(LocalLightData::kMaxShadowStart)))
                << LocalLightData::kShadowStartShift;
            gpu.sourceRadius = (std::max)(light.sourceRadius, 0.0f);
            gpu.volumetricScattering = (std::max)(light.volumetricScatteringIntensity, 0.0f);
            gpu.direction = LengthSquared(light.direction) > 1.0e-12f
                ? CoreEngine::Normalize(light.direction) : Vector3{ 0.0f, -1.0f, 0.0f };
            Vector3 up;
            LightManager::ComputeLightBasis(light, gpu.right, up);
            if (light.type == LightType::Spot) {
                LightManager::ComputeSpotConeCosines(light, gpu.cosOuter, gpu.cosInner);
            }

            const Vector3 color = LightPhotometry::TintedColor(light);
            const LightProfile* const profile =
                light.type == LightType::Area ? nullptr : emissions.GetProfile(light.profileId);
            const float intensity = LightPhotometry::StandardIntensity(light, profile);
            if (light.type != LightType::Area) {
                gpu.halfWidth = 0.5f * (std::max)(light.sourceLength, 0.0f);
                gpu.color = color * LightUnits::CandelaToShader(intensity);
                if (profile) {
                    gpu.flags |= LocalLightData::kHasProfileFlag;
                    gpu.emissionIndex = light.profileId - 1;
                }
                return gpu;
            }
            gpu.halfWidth = 0.5f * light.areaWidth;
            gpu.halfHeight = 0.5f * light.areaHeight;
            gpu.color = color * LightUnits::NitToShader(intensity, light.areaWidth * light.areaHeight);
            if (const LightEmissionLibrary::Picture* const picture = emissions.GetPicture(light.pictureId)) {
                const auto share = [](float average) { return 1.0f / (std::max)(average, 1.0e-3f); };
                const Vector3& average = picture->average;
                gpu.flags |= LocalLightData::kHasTextureFlag;
                gpu.emissionIndex = descriptors.GetSRVHeapIndex(picture->texture);
                gpu.color = { gpu.color.x * average.x, gpu.color.y * average.y, gpu.color.z * average.z };
                gpu.textureScale = { share(average.x), share(average.y), share(average.z) };
            }
            return gpu;
        }
    }

    void LightManager::Initialize(GraphicsCore& graphics, ShaderProgramCache* shaderPrograms)
    {
        descriptors_ = graphics.GetDescriptorAllocator();
        bufferManager_.Initialize(graphics, MAX_DIRECTIONAL_LIGHTS, MAX_TOTAL_LIGHTS);
        emissions_.Initialize(graphics);
        grid_.Initialize(graphics, shaderPrograms);
        bufferManager_.SetGridConstants(grid_.GetScreenConstants());

        // 総最大数ぶんを先に確保し、スロットは再確保しない（Light* がスロット生存中は安定）
        slots_.reserve(MAX_TOTAL_LIGHTS);
    }

    // ==================== 生成・破棄・参照 ====================

    void LightManager::SetupDefaults(Light& light, LightType type)
    {
        light.type = type;
        light.enabled = true;
        light.color = { 1.0f, 1.0f, 1.0f };
        light.castShadows = true;
        light.sourceRadius = 0.05f;

        // 生成位置は床（y=0）より上に置く。床面上（y=0）ぴったりに生成すると
        // 床への入射がかすめ角（NdotL≈0）になり、逆二乗減衰も相まって
        // 「ライトを追加したのに何も照らされない」ように見える
        switch (type) {
        case LightType::Directional:
            // 薄曇り相当の照度 [lx]
            light.intensity = 57143.0f;
            light.direction = { 0.0f, -1.0f, 0.0f };
            light.position = { 0.0f, 5.0f, 0.0f };  // 平行光のためギズモ表示位置のみに使用
            break;
        case LightType::Point:
            // 100,000 cd: 1m で 100,000 lx。快晴の太陽下でも存在が分かる光度
            light.intensity = 100000.0f;
            light.position = { 0.0f, 2.0f, 0.0f };
            light.range = 10.0f;
            break;
        case LightType::Spot:
            light.intensity = 100000.0f;
            light.position = { 0.0f, 3.0f, 0.0f };
            light.direction = { 0.0f, -1.0f, 0.0f };
            light.range = 10.0f;
            light.innerConeAngleDeg = 30.0f;
            light.outerConeAngleDeg = 45.0f;
            break;
        case LightType::Area:
            // 25,000 nt × 2m×2m：快晴の太陽（100,000 lx）と同じシェーダー単位の発光面
            light.intensity = 25000.0f;
            light.position = { 0.0f, 2.5f, 0.0f };
            light.direction = { 0.0f, -1.0f, 0.0f };
            light.range = 10.0f;
            light.areaWidth = 2.0f;
            light.areaHeight = 2.0f;
            break;
        }
    }

    LightHandle LightManager::CreateLight(LightType type, std::string name)
    {
        const bool isLocal = type != LightType::Directional;
        if (!HasRoomFor(type)) {
            // あふれている間の警告は、点光源・スポット・エリアを合わせて 1 回だけ出す
            if (!isLocal || !hasWarnedLocalFull_) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Graphics,
                    "ライト「{}」は空きができるまで光らない（{} {} 個まで）",
                    name, isLocal ? "点光源・スポット・エリアは合わせて" : "平行光源は", GetMaxLightCount(type));
                hasWarnedLocalFull_ = hasWarnedLocalFull_ || isLocal;
            }
            return {};
        }
        hasWarnedLocalFull_ = hasWarnedLocalFull_ && !isLocal;

        const size_t slotIndex = AcquireSlot();
        if (slotIndex >= slots_.size()) {
            return {};
        }
        Slot& slot = slots_[slotIndex];
        slot.alive = true;
        slot.light = Light{};
        SetupDefaults(slot.light, type);
        ++typeCounts_[static_cast<size_t>(type)];

        if (name.empty()) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%s %u", GetLightTypeName(type), GetLightCount(type));
            slot.light.name = buf;
        } else {
            slot.light.name = std::move(name);
        }

        return { static_cast<uint16_t>(slotIndex), slot.generation };
    }

    bool LightManager::DestroyLight(LightHandle handle)
    {
        if (!IsAlive(handle)) {
            return false;
        }
        ReleaseSlot(handle.index);
        return true;
    }

    size_t LightManager::AcquireSlot()
    {
        // 空きスロットを再利用し、無ければ末尾へ追加（reserve 済みのため再確保は起きない）
        size_t index = firstFreeHint_;
        while (index < slots_.size() && slots_[index].alive) {
            ++index;
        }
        firstFreeHint_ = index;
        if (index == slots_.size() && slots_.size() < MAX_TOTAL_LIGHTS) {
            slots_.emplace_back();
        }
        return index;
    }

    void LightManager::ReleaseSlot(size_t index)
    {
        Slot& slot = slots_[index];
        --typeCounts_[static_cast<size_t>(slot.light.type)];
        slot.alive = false;
        slot.generation++;  // 世代を進めて既存ハンドル・ポインタを無効化する
        slot.light = Light{};
        firstFreeHint_ = (std::min)(firstFreeHint_, index);
    }

    bool LightManager::ChangeType(LightHandle handle, LightType type)
    {
        Light* const light = FindMutableLight(handle);
        if (!light) {
            return false;
        }
        if (light->type == type) {
            return true;
        }
        const bool staysLocal = type != LightType::Directional && light->type != LightType::Directional;
        if (!staysLocal && !HasRoomFor(type)) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Graphics,
                "ライト「{}」を {} に変えられない（{} のライトは {} 個まで。{} のまま）",
                light->name, GetLightTypeName(type), GetLightTypeName(type), GetMaxLightCount(type),
                GetLightTypeName(light->type));
            return false;
        }
        --typeCounts_[static_cast<size_t>(light->type)];
        ++typeCounts_[static_cast<size_t>(type)];
        light->type = type;
        return true;
    }

    bool LightManager::HasRoomFor(LightType type) const
    {
        const uint32_t directional = GetLightCount(LightType::Directional);
        if (type == LightType::Directional) {
            return directional < MAX_DIRECTIONAL_LIGHTS;
        }
        return GetLightCount(LightType::Point) + GetLightCount(LightType::Spot) + GetLightCount(LightType::Area)
            < MAX_LOCAL_LIGHTS;
    }

    bool LightManager::IsAlive(LightHandle handle) const
    {
        if (!handle.IsValid() || handle.index >= slots_.size()) {
            return false;
        }
        const Slot& slot = slots_[handle.index];
        return slot.alive && slot.generation == handle.generation;
    }

    const Light* LightManager::GetLight(LightHandle handle) const
    {
        return IsAlive(handle) ? &slots_[handle.index].light : nullptr;
    }

    Light* LightManager::FindMutableLight(LightHandle handle)
    {
        return IsAlive(handle) ? &slots_[handle.index].light : nullptr;
    }

    bool LightManager::UpdateLight(LightHandle handle, Light values)
    {
        Light* const light = FindMutableLight(handle);
        if (!light) {
            return false;
        }
        values.type = light->type;
        values.name = std::move(light->name);
        *light = std::move(values);
        return true;
    }

    void LightManager::SetLightName(LightHandle handle, std::string name)
    {
        if (Light* const light = FindMutableLight(handle)) {
            light->name = std::move(name);
        }
    }

    LightHandle LightManager::FindLightByName(std::string_view name) const
    {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive && slots_[i].light.name == name) {
                return { static_cast<uint16_t>(i), slots_[i].generation };
            }
        }
        return {};
    }

    uint32_t LightManager::GetLightCount(LightType type) const
    {
        return typeCounts_[static_cast<size_t>(type)];
    }

    uint32_t LightManager::GetMaxLightCount(LightType type)
    {
        return type == LightType::Directional ? MAX_DIRECTIONAL_LIGHTS : MAX_LOCAL_LIGHTS;
    }

    // ==================== ディレクショナルの正準順 ====================

    std::vector<uint16_t> LightManager::CollectDirectionalSlotsCanonical() const
    {
        std::vector<uint16_t> indices;
        indices.reserve(MAX_DIRECTIONAL_LIGHTS);
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive && slots_[i].light.type == LightType::Directional) {
                indices.push_back(static_cast<uint16_t>(i));
            }
        }

        // 大気の太陽（無ければ先頭のまま）をメインとして先頭へ移動する。
        // シャドウマップ・シェーダーの gDirectionalLights[0]・RT シャドウの
        // インデックス 0 が常にメインライトを指すことを保証する
        auto sunIt = std::find_if(indices.begin(), indices.end(), [this](uint16_t idx) {
            return slots_[idx].light.isAtmosphereSun;
        });
        if (sunIt != indices.end() && sunIt != indices.begin()) {
            std::rotate(indices.begin(), sunIt, sunIt + 1);
        }
        return indices;
    }

    const Light* LightManager::GetDirectionalLight(size_t index) const
    {
        const std::vector<uint16_t> indices = CollectDirectionalSlotsCanonical();
        if (index >= indices.size()) {
            return nullptr;
        }
        return &slots_[indices[index]].light;
    }

    LightHandle LightManager::GetAtmosphereSunHandle() const
    {
        LightHandle firstDirectional{};
        for (size_t i = 0; i < slots_.size(); ++i) {
            const Slot& slot = slots_[i];
            if (!slot.alive || slot.light.type != LightType::Directional) {
                continue;
            }
            const LightHandle handle{ static_cast<uint16_t>(i), slot.generation };
            if (slot.light.isAtmosphereSun) {
                return handle;
            }
            if (!firstDirectional.IsValid()) {
                firstDirectional = handle;
            }
        }
        // フラグ付きライトが無い場合は最初のディレクショナルライトへフォールバック
        return firstDirectional;
    }

    LightHandle LightManager::GetAtmosphereMoonHandle() const
    {
        for (size_t i = 0; i < slots_.size(); ++i) {
            const Slot& slot = slots_[i];
            if (!slot.alive || slot.light.type != LightType::Directional) {
                continue;
            }
            // 同一ライトに両フラグが立っている場合は太陽として扱う（月はオプトイン・フォールバック無し）
            if (slot.light.isAtmosphereMoon && !slot.light.isAtmosphereSun) {
                return { static_cast<uint16_t>(i), slot.generation };
            }
        }
        return {};
    }

    Vector3 LightManager::GetEffectiveLightColorRGB(const Light& light) const
    {
        Vector3 color = LightPhotometry::TintedColor(light);
        if (&light == GetAtmosphereSunLight())
        {
            color.x *= atmosphereSunTransmittance_.x;
            color.y *= atmosphereSunTransmittance_.y;
            color.z *= atmosphereSunTransmittance_.z;
        }
        else if (&light == GetAtmosphereMoonLight())
        {
            color.x *= atmosphereMoonTransmittance_.x;
            color.y *= atmosphereMoonTransmittance_.y;
            color.z *= atmosphereMoonTransmittance_.z;
        }
        return color;
    }

    // ==================== GPU 転送 ====================

    void LightManager::ComputeLightBasis(const Light& light, Vector3& outRight, Vector3& outUp)
    {
        const Vector3 n = LengthSquared(light.direction) > 1.0e-12f
            ? CoreEngine::Normalize(light.direction) : Vector3{ 0.0f, -1.0f, 0.0f };
        // 決めてある右の向きを、光の向きに垂直に直して使う
        const Vector3 side = light.right - n * CoreEngine::Dot(light.right, n);
        if (LengthSquared(side) > 1.0e-6f) {
            outRight = CoreEngine::Normalize(side);
            outUp = CoreEngine::Cross(n, outRight);
            return;
        }
        Vector3 ref = { 0.0f, 1.0f, 0.0f };
        if (std::abs(CoreEngine::Dot(n, ref)) > 0.99f) {
            ref = { 1.0f, 0.0f, 0.0f };
        }
        outRight = CoreEngine::Normalize(CoreEngine::Cross(ref, n));
        outUp = CoreEngine::Cross(n, outRight);
    }

    float LightManager::GetStandardIntensity(const Light& light) const
    {
        const bool usesProfile = light.type == LightType::Point || light.type == LightType::Spot;
        return LightPhotometry::StandardIntensity(light, usesProfile ? emissions_.GetProfile(light.profileId) : nullptr);
    }

    void LightManager::ComputeSpotConeCosines(const Light& light, float& outCosOuter, float& outCosInner)
    {
        const float outerDeg = std::max(light.outerConeAngleDeg, 0.1f);
        const float innerDeg = std::clamp(light.innerConeAngleDeg, 0.0f, outerDeg);
        outCosOuter = std::cos(outerDeg * kDegToRad);
        outCosInner = std::cos(innerDeg * kDegToRad);
    }

    void LightManager::UpdateAll()
    {
        // ---- ディレクショナル（正準順。太陽・月には大気透過率を掛けた実効色を転送する）----
        std::vector<DirectionalLightData> gpuDirectionals;
        for (uint16_t slotIndex : CollectDirectionalSlotsCanonical()) {
            const Light& light = slots_[slotIndex].light;
            const Vector3 color = GetEffectiveLightColorRGB(light);

            DirectionalLightData gpu{};
            gpu.color = { color.x, color.y, color.z, 1.0f };
            gpu.direction = CoreEngine::Normalize(light.direction);
            gpu.intensity = LightUnits::LuxToShader(light.intensity);
            gpu.enabled = light.enabled ? 1u : 0u;
            gpuDirectionals.push_back(gpu);
        }

        bufferManager_.SetDirectionalLights(gpuDirectionals);

        // ---- 点光源・スポット・エリア（行の番号 = スロットの番号。空いた行は使わない行にする）----
        for (size_t i = 0; i < slots_.size(); ++i) {
            const Slot& slot = slots_[i];
            const bool isLocal = slot.alive && slot.light.type != LightType::Directional;
            bufferManager_.SetLocalLight(
                static_cast<uint32_t>(i), isLocal ? MakeLocalLightData(slot.light, emissions_, *descriptors_) : LocalLightData{});
        }

        // 格子は PrepareView で作り直すまで使わない
        grid_.Clear();
        bufferManager_.SetGridConstants(grid_.GetScreenConstants());
        shadowVolumeSRV_ = {};
    }

    void LightManager::PrepareView(
        ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, uint32_t width, uint32_t height)
    {
        bufferManager_.UploadLocalLights(cmdList);
        emissions_.Upload(cmdList);
        grid_.Build(cmdList, view, width, height, bufferManager_.GetLocalLights().first(slots_.size()));
        bufferManager_.SetGridConstants(grid_.GetScreenConstants());
        shadowVolumeSRV_ = {};
    }

    void LightManager::SetShadowVolume(D3D12_GPU_DESCRIPTOR_HANDLE srv, const LightCounts& constants)
    {
        shadowVolumeSRV_ = srv;
        bufferManager_.SetGridConstants(constants);
    }

    // ==================== GPU バインディング ====================

    void LightManager::SetLightsToCommandList(
        ShaderBinder& binder,
        RootSlot lightCounts,
        RootSlot directionalLights,
        RootSlot localLights,
        RootSlot gridList,
        RootSlot gridCells,
        RootSlot lightProfiles,
        RootSlot shadowVolume)
    {
        // 未解決スロット（そのシェーダーが参照しない物）は ShaderBinder 側で no-op になる。
        // ハンドルが 0 のとき（初期化前）は差せないので、ここで弾く
        if (const D3D12_GPU_VIRTUAL_ADDRESS address = bufferManager_.GetLightCountsGPUAddress(); address != 0) {
            binder.Set(lightCounts, address);
        }
        const auto bind = [&binder](RootSlot slot, D3D12_GPU_DESCRIPTOR_HANDLE handle) {
            if (handle.ptr != 0) {
                binder.Set(slot, handle);
            }
        };
        bind(directionalLights, bufferManager_.GetDirectionalLightsSRVHandle());
        bind(localLights, bufferManager_.GetLocalLightsSRVHandle());
        bind(gridList, grid_.GetScreen().list);
        bind(gridCells, grid_.GetScreen().cells);
        bind(lightProfiles, emissions_.GetProfilesSRVHandle());
        bind(shadowVolume, shadowVolumeSRV_);
    }

    D3D12_GPU_VIRTUAL_ADDRESS LightManager::GetLightCountsGPUAddress() const
    {
        return bufferManager_.GetLightCountsGPUAddress();
    }

    D3D12_GPU_DESCRIPTOR_HANDLE LightManager::GetDirectionalLightsSRVHandle() const
    {
        return bufferManager_.GetDirectionalLightsSRVHandle();
    }

    D3D12_GPU_DESCRIPTOR_HANDLE LightManager::GetLocalLightsSRVHandle() const
    {
        return bufferManager_.GetLocalLightsSRVHandle();
    }

    // ==================== その他 ====================

    void LightManager::ClearAllLights()
    {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive) {
                ReleaseSlot(i);
            }
        }

        // シーン切り替え時は透過率もリセットする（次のシーンが大気非対応でも変調が残らないように）
        atmosphereSunTransmittance_ = { 1.0f, 1.0f, 1.0f };
        atmosphereMoonTransmittance_ = { 1.0f, 1.0f, 1.0f };
    }

}
