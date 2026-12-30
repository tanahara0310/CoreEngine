#include "pch.h"
#include "ManyLightsVolume.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

#include "Camera/View/ViewInfo.h"
#include "Camera/View/ViewRays.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RayTracing/ManyLights/ManyLights.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Math/IntegerMath.h"
#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.ManyLights.VolumeShadow", true,
            "霧・半透明の物・水面・粒にも、点光源・スポット・エリアライトの影を付ける。切ると、柱の後ろの霧や粒まで光る" };

        CVar<int> cvCellPixels{
            "r.ManyLights.VolumeCellPixels", 16,
            "霧と半透明の影の格子で、升 1 つが覆う画面の大きさ [画素]。小さいほど影の縁が細かくなり、重くなる",
            CVarRange{ 8.0f, 64.0f } };

        CVar<int> cvSliceCount{
            "r.ManyLights.VolumeSlices", 64,
            "霧と半透明の影の格子の、奥行きの枚数。多いほど細かくなり、重くなる",
            CVarRange{ 16.0f, 128.0f } };

        CVar<float> cvDistance{
            "r.ManyLights.VolumeDistance", 100.0f,
            "霧と半透明の影の格子が届く奥行き [m]。これより遠い所の霧と半透明の物には影が付かない。"
            "ボリュメトリックフォグの届く距離の方が長いフレームは、そちらに合わせる",
            CVarRange{ 10.0f, 1000.0f } };

        CVar<int> cvRaysPerCell{
            "r.ManyLights.VolumeRays", 2,
            "霧と半透明の影の格子で、升 1 つが選ぶライトの数。多いほどざらつきが減り、重くなる",
            CVarRange{ 1.0f, 4.0f } };

        CVar<float> cvHistoryWeight{
            "r.ManyLights.VolumeHistoryWeight", 0.85f,
            "霧と半透明の影の格子で、前のフレームの分を混ぜる割合。大きいほどなめらかになり、動く影の遅れが増える。0 で混ぜない",
            CVarRange{ 0.0f, 0.98f } };

        /// @brief 手前の升ほど薄くする度合い（LightShadowVolume.hlsli の奥行きの分け方）
        constexpr float kDepthDistribution = 32.0f;
        /// @brief 1 枚の画像に並べる段の数（LightShadowVolume.hlsli の kLightShadowVolumeLayers と同じ値）
        constexpr uint32_t kLayerCount = 6;
        /// @brief 計算の 1 グループの 1 辺 [升]
        constexpr uint32_t kGroupSize = 4;
        /// @brief 霧（計算シェーダ）・雨粒（頂点シェーダ）・半透明の物（ピクセルシェーダ）が読む状態
        constexpr D3D12_RESOURCE_STATES kReadState =
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        /// @brief ManyLightsVolume.CS.hlsl の ManyLightsVolumeConstants
        struct alignas(16) ManyLightsVolumeConstants {
            Matrix4x4 prevViewProj;         // offset   0
            Vector4 prevViewZ;              // offset  64
            Vector3 viewPosition;           // offset  80
            uint32_t width;                 // offset  92
            Vector3 rayOrigin;              // offset  96
            uint32_t height;                // offset 108
            Vector3 rayStepX;               // offset 112
            uint32_t frameIndex;            // offset 124
            Vector3 rayStepY;               // offset 128
            uint32_t raysPerCell;           // offset 140
            Vector2 projectionZW;           // offset 144
            float historyWeight;            // offset 152
            float maxRayDistance;           // offset 156
            uint32_t hitInstanceTableIndex; // offset 160
            uint32_t hitSubMeshTableIndex;  // offset 164
            uint32_t cellPixels;            // offset 168
            float pad0;                     // offset 172
        };
        static_assert(sizeof(ManyLightsVolumeConstants) == 176, "ManyLightsVolumeConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kManyLightsVolumeConstantsFields[] = {
            CB_FIELD(ManyLightsVolumeConstants, prevViewProj), CB_FIELD(ManyLightsVolumeConstants, prevViewZ),
            CB_FIELD(ManyLightsVolumeConstants, viewPosition), CB_FIELD(ManyLightsVolumeConstants, width),
            CB_FIELD(ManyLightsVolumeConstants, rayOrigin), CB_FIELD(ManyLightsVolumeConstants, height),
            CB_FIELD(ManyLightsVolumeConstants, rayStepX), CB_FIELD(ManyLightsVolumeConstants, frameIndex),
            CB_FIELD(ManyLightsVolumeConstants, rayStepY), CB_FIELD(ManyLightsVolumeConstants, raysPerCell),
            CB_FIELD(ManyLightsVolumeConstants, projectionZW), CB_FIELD(ManyLightsVolumeConstants, historyWeight),
            CB_FIELD(ManyLightsVolumeConstants, maxRayDistance),
            CB_FIELD(ManyLightsVolumeConstants, hitInstanceTableIndex),
            CB_FIELD(ManyLightsVolumeConstants, hitSubMeshTableIndex),
            CB_FIELD(ManyLightsVolumeConstants, cellPixels), CB_FIELD(ManyLightsVolumeConstants, pad0),
        };
        CB_VERIFY_LAYOUT(ManyLightsVolumeConstants, kManyLightsVolumeConstantsFields);
        CB_BIND_HLSL(ManyLightsVolumeConstants, kManyLightsVolumeConstantsFields, "ManyLightsVolumeConstants");

        namespace VolumeBind {
            enum Slot : size_t {
                ManyLightsVolumeConstants, gLightCounts, gScene, gSceneDepth, gLocalLights, gLightGridList,
                gLightGridCells, gLightProfiles, gHistory, gVolume, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "ManyLightsVolumeConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gLightCounts",    ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gLocalLights",    ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridList",  ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridCells", ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightProfiles",  ShaderBindingType::SRV, BindingUsage::Required },
                { "gHistory",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gVolume",         ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 影の格子の引き方を、ライトの数の定数へ書き足す
        void FillVolumeLayout(LightCounts& counts, const ManyLightsVolumeInput& input, uint32_t cellPixels)
        {
            counts.shadowVolumeSize[0] = DivRoundUp(input.width, cellPixels);
            counts.shadowVolumeSize[1] = DivRoundUp(input.height, cellPixels);
            counts.shadowVolumeSize[2] = static_cast<uint32_t>(std::clamp(cvSliceCount.Get(), 16, 128));
            counts.shadowVolumeUvScale = {
                static_cast<float>(input.width) / static_cast<float>(cellPixels * counts.shadowVolumeSize[0]),
                static_cast<float>(input.height) / static_cast<float>(cellPixels * counts.shadowVolumeSize[1]) };
            counts.shadowVolumeDepthScale =
                kDepthDistribution / std::max({ cvDistance.Get(), input.distance, 1.0f });
            counts.shadowVolumeLogScale = 1.0f / std::log2(1.0f + kDepthDistribution);
        }

        /// @brief 影の格子の升の並びが同じか
        bool HasSameLayout(const LightCounts& a, const LightCounts& b)
        {
            return std::memcmp(a.shadowVolumeSize, b.shadowVolumeSize, sizeof(a.shadowVolumeSize)) == 0
                && a.shadowVolumeUvScale.x == b.shadowVolumeUvScale.x && a.shadowVolumeUvScale.y == b.shadowVolumeUvScale.y
                && a.shadowVolumeDepthScale == b.shadowVolumeDepthScale;
        }
    }

    bool ManyLightsVolume::IsEnabledByCVar()
    {
        return cvEnabled.Get();
    }

    bool ManyLightsVolume::Initialize(const RTEffectInitContext& init)
    {
        dxCommon_ = init.dxCommon;
        descriptorAllocator_ = init.descriptorAllocator;
        asMgr_ = init.asMgr;
        if (!dxCommon_ || !descriptorAllocator_ || !asMgr_ || !init.shaderProgramCache) {
            return false;
        }
        // 物の材質の表とテクスチャをヒープ内の番号で引く（Include/RayTracing/RTSceneTables.hlsli）
        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
        config.ConfigureSampler("gLinearWrap", SamplerConfig::Linear());
        config.ConfigureSampler("gSampler", SamplerConfig::LinearClamp());
        initialized_ = pass_.Create(dxCommon_->GetDevice(), *init.shaderProgramCache, L"ManyLightsVolume.CS.hlsl",
            "ManyLightsVolume", config, VolumeBind::kDecls, VolumeBind::Count);
        return initialized_;
    }

    void ManyLightsVolume::BeginFrame()
    {
        // 切っている間は画像を持たない
        if (initialized_ && textures_.HasTexture(0) && !(cvEnabled.Get() && ManyLights::IsEnabledByCVar())) {
            ReleaseVolumes();
        }
    }

    void ManyLightsVolume::OnResize(uint32_t, uint32_t)
    {
        if (initialized_) {
            ReleaseVolumes();
        }
    }

    void ManyLightsVolume::ReleaseVolumes()
    {
        for (uint32_t slot = 0; slot < kVolumeCount; ++slot) {
            textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, 0, 0, slot);
        }
        lastFrame_ = 0;
    }

    bool ManyLightsVolume::Build(ID3D12GraphicsCommandList* cmdList, const ManyLightsVolumeInput& input)
    {
        // 失敗した経路でも状態がデバッグ窓に出るように、先に埋める
        dispatchInfo_ = {};
        dispatchInfo_.passName = "ManyLightsVolume";
        dispatchInfo_.blasCount = asMgr_ ? asMgr_->GetBLASCount() : 0;

        if (!initialized_) {
            dispatchInfo_.status = RayTracingDispatchStatus::NotInitialized;
            return false;
        }
        if (!asMgr_->IsSupported()) {
            dispatchInfo_.status = RayTracingDispatchStatus::RayTracingUnsupported;
            return false;
        }
        if (!asMgr_->IsTLASReady()) {
            dispatchInfo_.status = RayTracingDispatchStatus::NoTLAS;
            return false;
        }
        if (!cmdList) {
            dispatchInfo_.status = RayTracingDispatchStatus::InvalidCommandList;
            return false;
        }
        if (!input.view || !input.view->isValid || input.lightCounts.gridLightCount == 0
            || input.sceneDepthSRV.ptr == 0 || input.width == 0 || input.height == 0) {
            dispatchInfo_.status = RayTracingDispatchStatus::Skipped;
            return false;
        }

        const uint32_t cellPixels = static_cast<uint32_t>(std::clamp(cvCellPixels.Get(), 8, 64));
        LightCounts counts = input.lightCounts;
        FillVolumeLayout(counts, input, cellPixels);
        const uint32_t* const size = counts.shadowVolumeSize;
        static constexpr const char* kNames[kVolumeCount] = { "ManyLights_ShadowVolume0", "ManyLights_ShadowVolume1" };
        for (uint32_t slot = 0; slot < kVolumeCount; ++slot) {
            RayTracingOutputViewSet::TextureOptions options{};
            options.depth = size[2] * kLayerCount;
            if (!textures_.EnsureTexture(dxCommon_, descriptorAllocator_, size[0], size[1], slot, "ManyLightsVolume",
                    kNames[slot], options)) {
                dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
                lastFrame_ = 0;
                return false;
            }
        }

        // 前のフレームも同じ並びで作っていれば、その結果と混ぜる
        const uint64_t frameNumber = dxCommon_->Frame().FrameNumber();
        const bool historyValid = lastFrame_ != 0 && lastFrame_ + 1 == frameNumber && HasSameLayout(counts, lightCounts_);
        const ViewInfo& view = *input.view;
        const Matrix4x4 projection = view.UnjitteredProjection();
        const Matrix4x4 viewProjection = view.viewMatrix * projection;
        const ViewRays rays = ViewRays::Build(view.viewMatrix, projection, view.position, input.width, input.height);

        ManyLightsVolumeConstants constants{};
        constants.prevViewProj = historyValid ? previousViewProjection_ : viewProjection;
        constants.prevViewZ = historyValid ? lightCounts_.gridViewZ : counts.gridViewZ;
        constants.viewPosition = view.position;
        constants.width = input.width;
        constants.rayOrigin = rays.rayOrigin;
        constants.height = input.height;
        constants.rayStepX = rays.rayStepX;
        constants.frameIndex = RTDebug::NoiseFrame(frameCount_++);
        constants.rayStepY = rays.rayStepY;
        constants.raysPerCell = static_cast<uint32_t>(std::clamp(cvRaysPerCell.Get(), 1, 4));
        constants.projectionZW = { view.projection.m[2][2], view.projection.m[3][2] };
        constants.historyWeight = historyValid ? std::clamp(cvHistoryWeight.Get(), 0.0f, 0.98f) : 0.0f;
        constants.maxRayDistance = ManyLights::GetMaxRayDistance();
        constants.hitInstanceTableIndex = input.hitTables.IsValid() ? input.hitTables.instanceTable : kRTHitNoTexture;
        constants.hitSubMeshTableIndex = input.hitTables.IsValid() ? input.hitTables.subMeshTable : kRTHitNoTexture;
        constants.cellPixels = cellPixels;

        previousViewProjection_ = viewProjection;
        lightCounts_ = counts;
        lastFrame_ = frameNumber;
        const uint32_t previous = current_;
        current_ ^= 1u;

        {
            BarrierBatch batch(cmdList);
            batch.Transition(textures_.Resource(current_), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            batch.Transition(textures_.Resource(previous), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        pass_.Bind(cmdList);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            const BindingTable& table = pass_.bindings;
            UploadRing& ring = dxCommon_->GetUploadRing();
            binder.Set(table[VolumeBind::ManyLightsVolumeConstants], ring.AllocateConstants(constants));
            binder.Set(table[VolumeBind::gLightCounts], ring.AllocateConstants(counts));
            binder.Set(table[VolumeBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(table[VolumeBind::gSceneDepth], input.sceneDepthSRV);
            binder.Set(table[VolumeBind::gLocalLights], input.localLightsSRV);
            binder.Set(table[VolumeBind::gLightGridList], input.lightGridListSRV);
            binder.Set(table[VolumeBind::gLightGridCells], input.lightGridCellsSRV);
            binder.Set(table[VolumeBind::gLightProfiles], input.lightProfilesSRV);
            binder.Set(table[VolumeBind::gHistory], textures_.GetSRVHandle(previous));
            binder.Set(table[VolumeBind::gVolume], textures_.GetUAVHandle(current_));
            binder.ValidateBeforeDraw(table);
        }
        cmdList->Dispatch(DivRoundUp(size[0], kGroupSize), DivRoundUp(size[1], kGroupSize), DivRoundUp(size[2], kGroupSize));
        {
            BarrierBatch batch(cmdList);
            batch.Transition(textures_.Resource(current_), kReadState);
        }

        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        dispatchInfo_.width = size[0];
        dispatchInfo_.height = size[1];
        dispatchInfo_.AddExtra("奥行きの枚数", static_cast<float>(size[2]));
        dispatchInfo_.AddExtra("届く奥行き [m]", kDepthDistribution / counts.shadowVolumeDepthScale);
        dispatchInfo_.AddExtra("升ごとの本数", static_cast<float>(constants.raysPerCell));
        return true;
    }
}
