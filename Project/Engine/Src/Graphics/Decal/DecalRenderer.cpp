#include "pch.h"
#include "DecalRenderer.h"

#include "Camera/View/ViewInfo.h"
#include "Camera/View/ViewRays.h"
#include "Graphics/Decal/DecalCVars.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Graphics/Render/GBuffer/GBufferMaterialTargets.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Upscaling/Upscaling.h"
#include "Math/IntegerMath.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace CoreEngine
{
    namespace
    {
        // DecalCommon.hlsli・DecalClassify.CS.hlsl と同じ値
        constexpr uint32_t kTileSize = 16;      ///< 升の 1 辺 [画素]
        constexpr uint32_t kMaskWords = DecalRenderer::kMaxVisible / 32; ///< 升 1 つが持つ印の語の数
        constexpr uint32_t kTilesPerRow = 128;  ///< 貼る計算を起動するときの、横 1 列の升の数
        constexpr uint32_t kClassifyGroupSize = kTileSize * 8; ///< 升を仕分ける 1 グループが受け持つ画素の 1 辺
        constexpr uint32_t kInitialArguments[] = { kTilesPerRow, 0, 1, 0 }; ///< グループの数 3 つと、升の数

        constexpr float kMinSize = 1.0e-4f;       ///< これより薄い箱は貼らない [m]
        constexpr float kDistanceFade = 0.2f;     ///< 見える距離の手前で薄くする幅（距離に対する割合）
        constexpr float kNearestDistance = 0.01f; ///< 画面の上の大きさを求めるときの、カメラからの距離の下限 [m]
        constexpr float kMinFadeDegrees = 0.1f;   ///< 角度で薄くする幅の下限 [度]

        namespace ClassifyBind {
            enum Slot : size_t {
                DecalConstants, gSceneDepth, gDecals, gDecalTiles, gDecalTileMasks, gDecalArguments, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DecalConstants",  ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecals",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecalTiles",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gDecalTileMasks", ShaderBindingType::UAV, BindingUsage::Required },
                { "gDecalArguments", ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace ApplyBind {
            enum Slot : size_t {
                DecalConstants, gSceneDepth, gMotionVector, gDecals, gDecalTiles, gDecalTileMasks, gDecalArguments,
                gAlbedoAO, gNormalRoughness, gEmissiveMetallic, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DecalConstants",    ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gMotionVector",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecals",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecalTiles",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecalTileMasks",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecalArguments",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gAlbedoAO",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gNormalRoughness",  ShaderBindingType::UAV, BindingUsage::Required },
                { "gEmissiveMetallic", ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 絵の貼り方を変えずに、縮んだ絵を斜めから見てもぼけにくくするサンプラー
        SamplerConfig MakeSampler()
        {
            SamplerConfig config = SamplerConfig::Anisotropic(8);
            config.addressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            return config;
        }

        /// @brief 深度を 4 画素ずつ読むサンプラー（画面の外は端の画素になる）
        SamplerConfig MakeDepthSampler()
        {
            SamplerConfig config = SamplerConfig::Point();
            config.addressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            return config;
        }

        float CosDegrees(float degrees)
        {
            return std::cos(degrees * std::numbers::pi_v<float> / 180.0f);
        }

        /// @brief 見た目だけで決まる値を、GPU へ渡す形にする
        DecalGpu::Instance MakeLookInstance(const DecalLook& look, const DescriptorAllocator& descriptors)
        {
            const DecalDocument& document = look.document;
            DecalGpu::Instance instance;
            const auto indexOf = [&](D3D12_GPU_DESCRIPTOR_HANDLE srv) {
                return srv.ptr != 0 ? descriptors.GetSRVHeapIndex(srv) : DecalGpu::kNoTexture;
            };
            instance.color = { document.color.x, document.color.y, document.color.z };
            instance.opacity = document.color.w;
            instance.colorStrength = document.colorStrength;
            instance.emissive = Vector3{ document.emissiveColor.x, document.emissiveColor.y, document.emissiveColor.z }
                * document.emissiveStrength;
            instance.colorTexture = indexOf(look.colorTexture);
            instance.opacityTexture = indexOf(look.opacityTexture);
            instance.normalTexture = indexOf(look.normalTexture);
            instance.surfaceTexture = indexOf(look.surfaceTexture);
            instance.emissiveTexture = indexOf(look.emissiveTexture);
            instance.surfaceMap = static_cast<uint32_t>(document.surfaceMap);
            instance.keepNormal = document.keepNormal;
            instance.normalScale = document.normalScale;
            // 凹凸の画像が無く、下の凹凸を全部残すなら、法線は変わらない
            const bool changesNormal = look.normalTexture.ptr != 0 || document.keepNormal < 1.0f;
            instance.normalStrength = changesNormal ? document.normalStrength : 0.0f;
            instance.roughness = document.roughness;
            instance.metallic = document.metallic;
            instance.roughnessStrength = document.roughnessStrength;
            instance.metallicStrength = document.metallicStrength;
            // AO はまとめの画像にだけ入っている
            const bool hasOcclusion = look.surfaceTexture.ptr != 0 && document.surfaceMap == DecalSurfaceMap::Packed;
            instance.occlusionStrength = hasOcclusion ? document.occlusionStrength : 0.0f;

            instance.cellScale = { 1.0f / document.columns, 1.0f / document.rows };
            instance.cellMargin = document.GetCellCount() > 1 ? look.halfTexel : 0.0f;

            const float fadeEnd = std::clamp(document.fadeEndDegrees, kMinFadeDegrees, 90.0f);
            instance.fadeEndCos = CosDegrees(fadeEnd);
            instance.fadeStartCos = CosDegrees(std::clamp(document.fadeStartDegrees, 0.0f, fadeEnd - kMinFadeDegrees));
            return instance;
        }

        /// @brief 並べた絵のうち、使う絵の左上（画像の UV）
        Vector2 GetCellOffset(const DecalDocument& document, int32_t cell, const Vector2& cellScale)
        {
            const int32_t cellCount = document.GetCellCount();
            if (cellCount <= 1) {
                return {};
            }
            const int32_t index = ((cell % cellCount) + cellCount) % cellCount;
            return { static_cast<float>(index % document.columns) * cellScale.x,
                static_cast<float>(index / document.columns) * cellScale.y };
        }
    }

    bool DecalRenderer::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = graphics;
        if (!graphics_ || !shaderPrograms) {
            return false;
        }
        // 絵をヒープの中の番号で引く
        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
        config.ConfigureSampler("gDecalSampler", MakeSampler());
        config.ConfigureSampler("gDepthSampler", MakeDepthSampler());
        ID3D12Device* const device = graphics_->GetDevice();
        dispatchSignature_ = CreateDispatchSignature(device);
        if (!dispatchSignature_
            || !classifyPass_.Create(device, *shaderPrograms, L"Engine/Assets/Shaders/Decal/DecalClassify.CS.hlsl",
                "DecalClassify", config, ClassifyBind::kDecls, ClassifyBind::Count)
            || !applyPass_.Create(device, *shaderPrograms, L"Engine/Assets/Shaders/Decal/DecalApply.CS.hlsl",
                "DecalApply", config, ApplyBind::kDecls, ApplyBind::Count)) {
            return false;
        }
        instances_.Initialize(*graphics_, kMaxVisible, "Decal_Instances");
        isInitialized_ = true;
        return true;
    }

    bool DecalRenderer::Select(const ViewInfo& view, uint32_t screenHeight, std::span<const DecalDraw> draws)
    {
        visible_.clear();
        if (!isInitialized_) {
            return false;
        }

        struct Candidate {
            const DecalDraw* draw;
            float pixels; ///< 画面の上の、長い方の辺の画素数
            float fade;   ///< 遠さと小ささで決まる濃さ
        };
        std::vector<Candidate> candidates;
        candidates.reserve(draws.size());
        const float distanceScale = DecalCVars::DistanceScale.Get();
        const float minPixels = DecalCVars::MinPixels.Get();
        // 奥行き 1m の所で、1m が何画素に映るか
        const float pixelsPerMeter = 0.5f * static_cast<float>(screenHeight) * view.projection.m[1][1];
        for (const DecalDraw& draw : draws) {
            const float sizeX = Length(draw.world.GetAxisX()) * draw.size.x;
            const float sizeY = Length(draw.world.GetAxisY()) * draw.size.y;
            const float sizeZ = Length(draw.world.GetAxisZ()) * draw.size.z;
            if (!draw.look || draw.opacity <= 0.0f || (std::min)({ sizeX, sizeY, sizeZ }) < kMinSize) {
                continue;
            }
            const float radius = 0.5f * std::sqrt(sizeX * sizeX + sizeY * sizeY + sizeZ * sizeZ);
            const Vector3 center = draw.world.GetTranslation();
            const float distance = (std::max)(Length(center - view.position) - radius, 0.0f);
            const float visibleDistance = draw.visibleDistance * distanceScale;
            if (distance >= visibleDistance) {
                continue;
            }
            const bool isOutside = std::any_of(view.frustum.planes.begin(), view.frustum.planes.end(),
                [&](const Plane& plane) { return plane.DistanceTo(center) < -radius; });
            if (isOutside) {
                continue;
            }
            const float pixels = (std::max)(sizeX, sizeY) * pixelsPerMeter / (std::max)(distance, kNearestDistance);
            if (pixels <= minPixels) {
                continue;
            }
            float fade = (std::min)((visibleDistance - distance) / (kDistanceFade * visibleDistance), 1.0f);
            if (minPixels > 0.0f) {
                fade *= (std::min)(pixels / minPixels - 1.0f, 1.0f);
            }
            candidates.push_back({ &draw, pixels, fade });
        }
        if (candidates.size() > kMaxVisible) {
            if (!hasWarnedOverflow_) {
                hasWarnedOverflow_ = true;
                Logger::GetInstance().Warnf(LogCategory::Graphics,
                    "デカール: 画面に映る数（{}）が上限の {} 枚を超えたので、小さく映る物を外しました",
                    candidates.size(), kMaxVisible);
            }
            std::nth_element(candidates.begin(), candidates.begin() + kMaxVisible, candidates.end(),
                [](const Candidate& a, const Candidate& b) { return a.pixels > b.pixels; });
            candidates.resize(kMaxVisible);
        }
        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
            return a.draw->order != b.draw->order ? a.draw->order < b.draw->order : a.draw->sequence < b.draw->sequence;
        });

        const DescriptorAllocator& descriptors = *graphics_->GetDescriptorAllocator();
        lookInstances_.clear();
        visible_.reserve(candidates.size());
        for (const Candidate& candidate : candidates) {
            const DecalDraw& draw = *candidate.draw;
            const auto [look, isNew] = lookInstances_.try_emplace(draw.look);
            if (isNew) {
                look->second = MakeLookInstance(*draw.look, descriptors);
            }
            DecalGpu::Instance& instance = visible_.emplace_back(look->second);
            // 箱の 1 辺を 1 とする座標の 1 成分は、箱の中心からの差と、ほかの 2 辺に垂直な向きとの内積になる
            const Vector3 edgeX = draw.world.GetAxisX() * draw.size.x;
            const Vector3 edgeY = draw.world.GetAxisY() * draw.size.y;
            const Vector3 edgeZ = draw.world.GetAxisZ() * draw.size.z;
            const float inverseVolume = 1.0f / Dot(edgeX, Cross(edgeY, edgeZ));
            const Vector3 fromCenter = view.position - draw.world.GetTranslation();
            instance.boxX = Cross(edgeY, edgeZ) * inverseVolume;
            instance.boxY = Cross(edgeZ, edgeX) * inverseVolume;
            instance.boxZ = Cross(edgeX, edgeY) * inverseVolume;
            instance.boxOffsetX = Dot(fromCenter, instance.boxX);
            instance.boxOffsetY = Dot(fromCenter, instance.boxY);
            instance.boxOffsetZ = Dot(fromCenter, instance.boxZ);
            instance.forward = Normalize(draw.world.GetAxisZ());
            instance.color = instance.color * draw.color;
            instance.opacity *= draw.opacity * candidate.fade;
            instance.cellOffset = GetCellOffset(draw.look->document, draw.cell, instance.cellScale);
        }
        return !visible_.empty();
    }

    bool DecalRenderer::EnsureTileBuffers(uint32_t width, uint32_t height)
    {
        const uint32_t tileCount = DivRoundUp(width, kTileSize) * DivRoundUp(height, kTileSize);
        if (tileCapacity_ == tileCount) {
            return true;
        }
        tileCapacity_ = 0;
        for (GpuStructuredBuffer* const buffer : { &tiles_, &tileMasks_, &arguments_ }) {
            buffer->Release(*graphics_);
        }
        if (!tiles_.Create(*graphics_, 2 * sizeof(uint32_t), tileCount, "Decal_Tiles")
            || !tileMasks_.Create(*graphics_, sizeof(uint32_t), tileCount * kMaskWords, "Decal_TileMasks")
            || !arguments_.Create(*graphics_, sizeof(uint32_t), static_cast<uint32_t>(std::size(kInitialArguments)),
                "Decal_Arguments")) {
            return false;
        }
        tileCapacity_ = tileCount;
        return true;
    }

    void DecalRenderer::Classify(
        ID3D12GraphicsCommandList* cmdList, D3D12_GPU_VIRTUAL_ADDRESS constants, const GBufferMaterialTargets& targets)
    {
        classifyPass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = classifyPass_.bindings;
        binder.Set(table[ClassifyBind::DecalConstants], constants);
        binder.Set(table[ClassifyBind::gSceneDepth], targets.sceneDepth);
        binder.Set(table[ClassifyBind::gDecals], instances_.Srv());
        binder.Set(table[ClassifyBind::gDecalTiles], tiles_.uav.Gpu());
        binder.Set(table[ClassifyBind::gDecalTileMasks], tileMasks_.uav.Gpu());
        binder.Set(table[ClassifyBind::gDecalArguments], arguments_.uav.Gpu());
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(
            DivRoundUp(targets.width, kClassifyGroupSize), DivRoundUp(targets.height, kClassifyGroupSize), 1);
    }

    void DecalRenderer::Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const GBufferMaterialTargets& targets)
    {
        if (!isInitialized_ || !cmdList || visible_.empty() || targets.width == 0 || targets.height == 0
            || !EnsureTileBuffers(targets.width, targets.height)) {
            return;
        }
        UploadRing& uploadRing = graphics_->GetUploadRing();
        const UploadAllocation initialArguments = uploadRing.AllocateArray<uint32_t>(kInitialArguments);
        if (!initialArguments.IsValid()) {
            return;
        }
        const ViewRays rays =
            ViewRays::Build(view.viewMatrix, view.projection, view.position, targets.width, targets.height);
        DecalGpu::Constants constants;
        constants.rayOrigin = rays.rayOrigin;
        constants.rayStepX = rays.rayStepX;
        constants.rayStepY = rays.rayStepY;
        constants.decalCount = instances_.Set(visible_);
        constants.width = targets.width;
        constants.height = targets.height;
        constants.projectionZW = { view.projection.m[2][2], view.projection.m[3][2] };
        constants.debugTiles = DecalCVars::DebugTiles.Get() ? 1u : 0u;
        constants.textureGradientScale = std::exp2(Upscaling::GetTextureLodBias());
        const D3D12_GPU_VIRTUAL_ADDRESS constantsAddress = uploadRing.AllocateConstants(constants);

        {
            BarrierBatch batch(cmdList);
            batch.Transition(arguments_.resource, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        cmdList->CopyBufferRegion(arguments_.resource.Get(), 0,
            initialArguments.resource, initialArguments.resourceOffset, sizeof(kInitialArguments));
        {
            BarrierBatch batch(cmdList);
            for (GpuStructuredBuffer* const buffer : { &tiles_, &tileMasks_, &arguments_ }) {
                batch.Transition(buffer->resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        Classify(cmdList, constantsAddress, targets);
        {
            BarrierBatch batch(cmdList);
            batch.Transition(tiles_.resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(tileMasks_.resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            batch.Transition(arguments_.resource,
                D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }

        applyPass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = applyPass_.bindings;
        binder.Set(table[ApplyBind::DecalConstants], constantsAddress);
        binder.Set(table[ApplyBind::gSceneDepth], targets.sceneDepth);
        binder.Set(table[ApplyBind::gMotionVector], targets.motionVector);
        binder.Set(table[ApplyBind::gDecals], instances_.Srv());
        binder.Set(table[ApplyBind::gDecalTiles], tiles_.srv.Gpu());
        binder.Set(table[ApplyBind::gDecalTileMasks], tileMasks_.srv.Gpu());
        binder.Set(table[ApplyBind::gDecalArguments], arguments_.srv.Gpu());
        binder.Set(table[ApplyBind::gAlbedoAO], targets.albedoAO);
        binder.Set(table[ApplyBind::gNormalRoughness], targets.normalRoughness);
        binder.Set(table[ApplyBind::gEmissiveMetallic], targets.emissiveMetallic);
        binder.ValidateBeforeDraw(table);
        cmdList->ExecuteIndirect(dispatchSignature_.Get(), 1, arguments_.resource.Get(), 0, nullptr, 0);
    }
}
