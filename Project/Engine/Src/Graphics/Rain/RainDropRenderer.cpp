#include "pch.h"
#include "RainDropRenderer.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Light/LightPhotometry.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Rain/RainCVars.h"
#include "Graphics/Rain/RainGpuTypes.h"
#include "Graphics/Rain/RainMap.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Water/WaterSurfaceData.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        constexpr UINT kVerticesPerDrop = 6;
        /// @brief ライトの届き方を比べる点の、カメラの前への距離 [m]
        constexpr float kLightProbeForward = 5.0f;
        /// @brief 空の光があるシーンで、平行光源の明るさのうち、雲や空気に散って雨粒へ届く割合
        constexpr float kScatteredSunRatio = 0.2f;

        namespace DropBind {
            enum Slot : size_t {
                RainDropConstants, gRainMapView, gLightCounts, gRainMap, gSkyIrradianceSH, gLightShadowVolume, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RainDropConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gRainMapView",      ShaderBindingType::CBV, BindingUsage::Required },
                { "gLightCounts",      ShaderBindingType::CBV, BindingUsage::Required },
                { "gRainMap",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gSkyIrradianceSH",  ShaderBindingType::SRV, BindingUsage::Required },
                // 影の格子を作らないフレームでは差さない（そのときシェーダーは読まない）
                { "gLightShadowVolume", ShaderBindingType::SRV, BindingUsage::Conditional },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 雨の範囲をよく照らすライトを、強い順に選ぶ
        /// @return 選んだ数
        uint32_t CollectLights(
            const LightManager& manager, const Vector3& probe, RainGpu::DropLight (&lights)[RainGpu::kMaxDropLights])
        {
            struct Candidate {
                float strength;
                const Light* light;
                LightType type;
            };
            static thread_local std::vector<Candidate> candidates;
            candidates.clear();
            manager.ForEachLocalLight([&](LightHandle, const Light& light) {
                const float distance = Length(light.position - probe);
                if (light.type == LightType::Area || !light.enabled || light.intensity <= 0.0f
                    || distance > light.range + RainGpu::kDropLightReach) {
                    return;
                }
                candidates.push_back({ manager.GetStandardIntensity(light) / (std::max)(distance * distance, 1.0f), &light, light.type });
            });
            const size_t count = (std::min)(candidates.size(), std::size(lights));
            std::ranges::partial_sort(
                candidates, candidates.begin() + count, std::ranges::greater{}, &Candidate::strength);
            for (size_t i = 0; i < count; ++i) {
                const Light& light = *candidates[i].light;
                RainGpu::DropLight& gpu = lights[i];
                gpu.position = light.position;
                gpu.range = light.range;
                gpu.color = LightPhotometry::TintedColor(light) * LightUnits::CandelaToShader(manager.GetStandardIntensity(light));
                if (candidates[i].type == LightType::Spot) {
                    gpu.direction = Normalize(light.direction);
                    LightManager::ComputeSpotConeCosines(light, gpu.cosOuter, gpu.cosInner);
                }
            }
            return static_cast<uint32_t>(count);
        }

        /// @brief 平行光源がまわりから回り込んで届く明るさ（空の光が無いシーンの環境光と同じ式）
        Vector3 DirectionalAmbient(const LightManager& manager)
        {
            Vector3 ambient{};
            for (uint32_t i = 0; i < manager.GetLightCount(LightType::Directional); ++i) {
                const Light* const light = manager.GetDirectionalLight(i);
                if (light && light->enabled) {
                    const float halfLambert = 0.5f - 0.5f * Normalize(light->direction).y;
                    ambient += manager.GetEffectiveLightColorRGB(*light)
                        * (LightUnits::LuxToShader(light->intensity) * halfLambert);
                }
            }
            return ambient;
        }
    }

    bool RainDropRenderer::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = graphics;
        return CreatePipeline(drops_, *shaderPrograms, L"Engine/Assets/Shaders/Rain/RainDrop.VS.hlsl",
                L"Engine/Assets/Shaders/Rain/RainDrop.PS.hlsl", "RainDrop")
            && CreatePipeline(splashes_, *shaderPrograms, L"Engine/Assets/Shaders/Rain/RainSplash.VS.hlsl",
                L"Engine/Assets/Shaders/Rain/RainSplash.PS.hlsl", "RainSplash");
    }

    bool RainDropRenderer::CreatePipeline(Pipeline& pipeline, ShaderProgramCache& shaderPrograms,
        const wchar_t* vertexPath, const wchar_t* pixelPath, const char* name)
    {
        Logger& log = Logger::GetInstance();
        const ShaderProgram* const program =
            shaderPrograms.GetOrCreateGraphics(vertexPath, pixelPath, name, L"vs_6_6", L"ps_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "{}: シェーダーをコンパイルできませんでした", name);
            return false;
        }
        const auto result = pipeline.rootSignature.Build(
            graphics_->GetDevice(), program->GetReflection(), RootSignatureConfig{});
        if (!result.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: ルートシグネチャを作れませんでした: {}", name, result.errorMessage);
            return false;
        }
        try {
            pipeline.bindings =
                BindingTable::Resolve(program->GetReflection(), DropBind::kDecls, DropBind::Count, name);
        } catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: シェーダーの結線が宣言と合いません: {}", name, e.what());
            return false;
        }
        pipeline.states = std::make_unique<PipelineStateManager>();
        return pipeline.states->CreateBuilder()
            .SetDebugName(name)
            .SetInputLayoutFromReflection(program->GetReflection())
            .SetRasterizer(D3D12_CULL_MODE_NONE, D3D12_FILL_MODE_SOLID)
            .SetDepthStencil(true, false)
            .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
            .Build(graphics_->GetDevice(), program->GetVS(), program->GetPS(),
                pipeline.rootSignature.GetRootSignature(), { BlendMode::kBlendModeNormal });
    }

    void RainDropRenderer::Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const RainState& state,
        const RainDropInput& input)
    {
        if (!cmdList || !input.map || input.viewHeight == 0 || input.skyIrradianceSH.ptr == 0) {
            return;
        }
        const Matrix4x4& v = view.viewMatrix;
        RainGpu::DropConstants constants;
        constants.viewProjection = view.viewProjection;
        constants.cameraPosition = view.position;
        constants.cameraRight = { v.m[0][0], v.m[1][0], v.m[2][0] };
        constants.cameraUp = { v.m[0][1], v.m[1][1], v.m[2][1] };
        constants.cameraForward = { v.m[0][2], v.m[1][2], v.m[2][2] };
        constants.time = state.weather.time;
        constants.pixelAngle = 2.0f / (view.projection.m[1][1] * static_cast<float>(input.viewHeight));
        constants.skyLightScale = input.skyLightScale;
        constants.rainDirection = state.mapDirection;
        if (input.lights) {
            constants.lightCount = CollectLights(
                *input.lights, view.position + constants.cameraForward * kLightProbeForward, constants.lights);
            constants.ambientLight =
                DirectionalAmbient(*input.lights) * (input.skyLightScale > 0.0f ? kScatteredSunRatio : 1.0f);
        }
        if (input.water && input.water->regionValid != 0) {
            constants.waterEnabled = 1;
            constants.waterHeight = input.water->waterHeight;
            constants.waterRegion = { input.water->regionCenterXZ[0], input.water->regionCenterXZ[1],
                input.water->regionHalfExtentXZ[0], input.water->regionHalfExtentXZ[1] };
        }
        UploadRing& ring = graphics_->GetUploadRing();
        const D3D12_GPU_VIRTUAL_ADDRESS constantsAddress = ring.AllocateConstants(constants);
        const D3D12_GPU_VIRTUAL_ADDRESS mapAddress = ring.AllocateConstants(input.map->GetView());
        const D3D12_GPU_VIRTUAL_ADDRESS lightCountsAddress =
            input.lights ? input.lights->GetLightCountsGPUAddress() : ring.AllocateConstants(LightCounts{});
        const D3D12_GPU_DESCRIPTOR_HANDLE lightShadowVolume =
            input.lights ? input.lights->GetShadowVolumeSRVHandle() : D3D12_GPU_DESCRIPTOR_HANDLE{};

        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const auto draw = [&](Pipeline& pipeline, int maxCount) {
            const UINT count = static_cast<UINT>(static_cast<float>(maxCount) * state.weather.amount);
            if (count == 0) {
                return;
            }
            cmdList->SetGraphicsRootSignature(pipeline.rootSignature.GetRootSignature());
            cmdList->SetPipelineState(pipeline.states->GetPipelineState(BlendMode::kBlendModeNormal));
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
            const BindingTable& table = pipeline.bindings;
            binder.Set(table[DropBind::RainDropConstants], constantsAddress);
            binder.Set(table[DropBind::gRainMapView], mapAddress);
            binder.Set(table[DropBind::gLightCounts], lightCountsAddress);
            if (lightShadowVolume.ptr != 0) {
                binder.Set(table[DropBind::gLightShadowVolume], lightShadowVolume);
            }
            binder.Set(table[DropBind::gRainMap], input.map->GetHeights());
            binder.Set(table[DropBind::gSkyIrradianceSH], input.skyIrradianceSH);
            binder.ValidateBeforeDraw(table);
            cmdList->DrawInstanced(kVerticesPerDrop, count, 0, 0);
            };
        draw(drops_, RainCVars::MaxDrops.Get());
        draw(splashes_, RainCVars::MaxSplashes.Get());
    }
}
