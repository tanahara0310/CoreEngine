#include "pch.h"
#include "FrameBlackboard.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"

namespace CoreEngine
{
    const char* const FrameBlackboard::SceneColor = "SceneColor";
    const char* const FrameBlackboard::SceneColorSnapshot = "SceneColorSnapshot";
    const char* const FrameBlackboard::SceneDepth = "SceneDepth";
    const char* const FrameBlackboard::SceneDepthCopy = "SceneDepthCopy";
    const char* const FrameBlackboard::ReflectionColor = "ReflectionColor";
    const char* const FrameBlackboard::ReflectionDepth = "ReflectionDepth";
    const char* const FrameBlackboard::SSAO = "SSAO";
    const char* const FrameBlackboard::RTAO = "RTAO";
    const char* const FrameBlackboard::DDGIScreen = "DDGIScreen";
    const char* const FrameBlackboard::ManyLightsDiffuse = "ManyLightsDiffuse";
    const char* const FrameBlackboard::ManyLightsSpecular = "ManyLightsSpecular";
    const char* const FrameBlackboard::RTReflection = "RTReflection";
    const char* const FrameBlackboard::ShadowMask = "ShadowMask";
    const char* const FrameBlackboard::RTShadowMask = "RTShadowMask";
    const char* const FrameBlackboard::CloudBuffer = "CloudBuffer";
    const char* const FrameBlackboard::CloudShadowMap = "CloudShadowMap";
    const char* const FrameBlackboard::WaterCaustics = "WaterCaustics";
    const char* const FrameBlackboard::RTWaterCaustics = "RTWaterCaustics";
    const char* const FrameBlackboard::RTWaterRefractionColor = "RTWaterRefractionColor";
    const char* const FrameBlackboard::RTWaterReflectionColor = "RTWaterReflectionColor";
    const char* const FrameBlackboard::RTWaterSunVisibility = "RTWaterSunVisibility";
    const char* const FrameBlackboard::RTWaterSeabedHeight = "RTWaterSeabedHeight";
    const char* const FrameBlackboard::WaterShoreFoam = "WaterShoreFoam";
    const char* const FrameBlackboard::BackBuffer = "BackBuffer";
    const char* const FrameBlackboard::PostEffectFinal = "PostEffectFinal";
    const char* const FrameBlackboard::GBufferAlbedoAO = "GBufferAlbedoAO";
    const char* const FrameBlackboard::GBufferNormalRoughness = "GBufferNormalRoughness";
    const char* const FrameBlackboard::GBufferEmissiveMetallic = "GBufferEmissiveMetallic";
    const char* const FrameBlackboard::GBufferMotionVector = "GBufferMotionVector";
    const char* const FrameBlackboard::TAAHistory = "TAAHistory";
    const char* const FrameBlackboard::TAAOutput = "TAAOutput";
    const char* const FrameBlackboard::UpscaleMotion = "UpscaleMotion";
    const char* const FrameBlackboard::UpscalePreviousColor = "UpscalePreviousColor";
    const char* const FrameBlackboard::UpscaleOutput = "UpscaleOutput";
    const char* const FrameBlackboard::CASOutput = "CASOutput";
    const char* const FrameBlackboard::FFTOceanDisplacement = "FFTOceanDisplacement";
    const char* const FrameBlackboard::SkySpecular = "SkySpecular";
    const char* const FrameBlackboard::WaterSeaMap = "WaterSeaMap";
    const char* const FrameBlackboard::VolumetricFog = "VolumetricFog";
    const char* const FrameBlackboard::VolumetricSunDepth = "VolumetricSunDepth";

    const char* FrameBlackboard::RTShadowMaskOf(uint32_t shadowSlot)
    {
        static const char* const kNames[kRTShadowMaskCount] = {
            RTShadowMask, "RTShadowMask1", "RTShadowMask2", "RTShadowMask3",
            "RTShadowMaskLocal0", "RTShadowMaskLocal1", "RTShadowMaskLocal2", "RTShadowMaskLocal3",
        };
        return shadowSlot < kRTShadowMaskCount ? kNames[shadowSlot] : nullptr;
    }

    std::string FrameBlackboard::MakePostEffectIntermediateName(size_t index)
    {
        // 接頭辞の実体は RenderTargetNames が唯一持つ。ここで文字列リテラルを再掲すると、
        // 名前を変えたときに論理名と物理ターゲット名が静かに食い違う。
        return std::string(RenderTargetNames::PostEffectIntermediatePrefix) + std::to_string(index);
    }

    void FrameBlackboardResource::Reset()
    {
        srvHandle = {};
        resource = nullptr;
        isValid = false;
    }

    void FrameBlackboard::Reset()
    {
        resources_.clear();
    }

    void FrameBlackboard::SetResource(
        const std::string& name,
        D3D12_GPU_DESCRIPTOR_HANDLE srvHandle,
        GpuResource* resource)
    {
        FrameBlackboardResource& entry = resources_[name];
        entry.name = name;
        entry.srvHandle = srvHandle;
        entry.resource = resource;
        entry.isValid = (srvHandle.ptr != 0) || (resource != nullptr && resource->IsValid());
    }

    void FrameBlackboard::InvalidateResource(const std::string& name)
    {
        FrameBlackboardResource& entry = resources_[name];
        entry.name = name;
        entry.Reset();
    }

    const FrameBlackboardResource* FrameBlackboard::GetResource(const std::string& name) const
    {
        auto it = resources_.find(name);
        if (it == resources_.end()) {
            return nullptr;
        }
        return &it->second;
    }

    bool FrameBlackboard::TryGetSrvHandle(const std::string& name, D3D12_GPU_DESCRIPTOR_HANDLE& outHandle) const
    {
        const FrameBlackboardResource* entry = GetResource(name);
        if (!entry || !entry->isValid || entry->srvHandle.ptr == 0) {
            return false;
        }
        outHandle = entry->srvHandle;
        return true;
    }

    bool FrameBlackboard::HasResource(const std::string& name) const
    {
        const FrameBlackboardResource* entry = GetResource(name);
        return entry && entry->isValid;
    }

    bool FrameBlackboard::TryResolveResource(
        const std::string& name,
        GpuResource*& outResource) const
    {
        const FrameBlackboardResource* entry = GetResource(name);
        if (!entry || !entry->isValid || !entry->resource || !entry->resource->IsValid()) {
            return false;
        }

        outResource = entry->resource;
        return true;
    }
}
