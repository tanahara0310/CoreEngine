#include "pch.h"
#include "RTReflection.h"

#include <exception>
#include <iterator>
#include <string>

#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/IntegerMath.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvEnabled{
            "r.RTReflection.Enabled", false,
            "つやのある面に、まわりの物をレイトレーシングで映す。切ると空の映り込みだけになる" };

        CVar<float> cvIntensity{
            "r.RTReflection.Intensity", 1.0f,
            "レイの結果を使う割合。0 で空の映り込みだけ・1 でレイの結果のまま",
            CVarRange{ 0.0f, 1.0f } };

        CVar<float> cvMaxRoughness{
            "r.RTReflection.MaxRoughness", 0.5f,
            "この粗さ以上の面ではレイを撃たず、空の映り込みを使う。大きいほど粗い面にも物が映り、重くなる",
            CVarRange{ 0.05f, 1.0f } };

        CVar<float> cvRoughnessFade{
            "r.RTReflection.RoughnessFade", 0.1f,
            "粗さの上限の手前で、レイの結果から空の映り込みへ移す幅",
            CVarRange{ 0.0f, 0.5f } };

        CVar<float> cvMaxDistance{
            "r.RTReflection.MaxDistance", 500.0f,
            "レイの長さ [m]。これより遠い物は映らず、終わりに近い物は空の色へ溶ける",
            CVarRange{ 1.0f, 5000.0f } };

        /// @brief RTReflection.CS.hlsl の RTReflectionConstants
        struct alignas(16) RTReflectionConstants {
            Matrix4x4 invViewProj;   // offset   0
            Vector3 viewPosition;    // offset  64
            uint32_t width;          // offset  76
            uint32_t height;         // offset  80
            float intensity;         // offset  84
            float maxRoughness;      // offset  88
            float roughnessFade;     // offset  92
            float maxRayDistance;    // offset  96
            uint32_t waterEnabled;   // offset 100
            float waterHeight;       // offset 104
            float pad0;              // offset 108
            Vector4 waterRegion;     // offset 112
            Vector4 backgroundColor; // offset 128
        };
        static_assert(sizeof(RTReflectionConstants) == 144, "RTReflectionConstants と HLSL の cbuffer の大きさが違う");

        constexpr Cb::Field kRTReflectionConstantsFields[] = {
            CB_FIELD(RTReflectionConstants, invViewProj), CB_FIELD(RTReflectionConstants, viewPosition),
            CB_FIELD(RTReflectionConstants, width), CB_FIELD(RTReflectionConstants, height),
            CB_FIELD(RTReflectionConstants, intensity), CB_FIELD(RTReflectionConstants, maxRoughness),
            CB_FIELD(RTReflectionConstants, roughnessFade), CB_FIELD(RTReflectionConstants, maxRayDistance),
            CB_FIELD(RTReflectionConstants, waterEnabled), CB_FIELD(RTReflectionConstants, waterHeight),
            CB_FIELD(RTReflectionConstants, pad0), CB_FIELD(RTReflectionConstants, waterRegion),
            CB_FIELD(RTReflectionConstants, backgroundColor),
        };
        CB_VERIFY_LAYOUT(RTReflectionConstants, kRTReflectionConstantsFields);
        CB_BIND_HLSL(RTReflectionConstants, kRTReflectionConstantsFields, "RTReflectionConstants");

        namespace TraceBind {
            enum Slot : size_t {
                RTReflectionConstants, RTHitShadingConstants, gScene, gSceneDepth, gNormalRoughness, gReflectionOutput, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RTReflectionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "RTHitShadingConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",           ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionOutput",     ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    bool RTReflection::IsEnabledByCVar()
    {
        return cvEnabled.Get();
    }

    bool RTReflection::Initialize(const RTEffectInitContext& init)
    {
        Logger& log = Logger::GetInstance();
        dxCommon_ = init.dxCommon;
        descriptorAllocator_ = init.descriptorAllocator;
        asMgr_ = init.asMgr;
        if (!dxCommon_ || !descriptorAllocator_ || !asMgr_ || !init.shaderProgramCache) {
            return false;
        }

#ifdef CORE_EDITOR
        shaderProgramCache_ = init.shaderProgramCache;
#endif
        const ShaderProgram* program =
            init.shaderProgramCache->GetOrCreateCompute(L"RTReflection.CS.hlsl", "RTReflection", L"cs_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "RTReflection: シェーダーをコンパイルできませんでした");
            return false;
        }

        // 物の材質の表とテクスチャをヒープ内の番号で引く（Include/RayTracing/RTSceneTables.hlsli）
        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
        config.ConfigureSampler("gLinearWrap", SamplerConfig::Linear());
        const auto buildResult = rootSigMgr_.Build(dxCommon_->GetDevice(), program->GetReflection(), config);
        if (!buildResult.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "RTReflection: ルートシグネチャを作れませんでした: {}", buildResult.errorMessage);
            return false;
        }

        try {
            bindings_ = BindingTable::Resolve(program->GetReflection(), TraceBind::kDecls, TraceBind::Count, "RTReflection");
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "RTReflection: シェーダーの結線が宣言と合いません: {}", e.what());
            return false;
        }

        pipelineState_ = ComputePipelineUtil::Create(
            dxCommon_->GetDevice(), rootSigMgr_.GetRootSignature(), program->GetCS(), "RTReflection");
        initialized_ = pipelineState_ != nullptr;
        return initialized_;
    }

    void RTReflection::BeginFrame()
    {
        dispatchedThisFrame_ = false;
        // 切っている間は画像を持たない
        if (initialized_ && !cvEnabled.Get() && textures_.HasTexture(kSlotOutput)) {
            textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, 0, 0, kSlotOutput);
        }
    }

    void RTReflection::OnResize(uint32_t width, uint32_t height)
    {
        if (initialized_) {
            textures_.ReleaseIfSizeMismatch(dxCommon_, descriptorAllocator_, width, height, kSlotOutput);
        }
    }

    void RTReflection::SyncSettingsFromCVars()
    {
        settings_.intensity = cvIntensity.Get();
        settings_.maxRoughness = cvMaxRoughness.Get();
        settings_.roughnessFade = cvRoughnessFade.Get();
        settings_.maxDistance = cvMaxDistance.Get();
    }

    bool RTReflection::Trace(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input)
    {
        SyncSettingsFromCVars();

        // 失敗した経路でも状態がデバッグ窓に出るように、先に埋める
        dispatchInfo_ = {};
        dispatchInfo_.passName = "RTReflection";
        dispatchInfo_.width = input.width;
        dispatchInfo_.height = input.height;
        dispatchInfo_.blasCount = asMgr_ ? asMgr_->GetBLASCount() : 0;
        dispatchInfo_.AddExtra("maxRoughness", settings_.maxRoughness);
        dispatchInfo_.AddExtra("maxDistance[m]", settings_.maxDistance);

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
        // 材質の表が無いフレームは当たった面を照らせないので撃たない
        if (!input.hitShading.enabled || input.sceneDepthSRV.ptr == 0 || input.normalRoughnessSRV.ptr == 0
            || input.width == 0 || input.height == 0) {
            dispatchInfo_.status = RayTracingDispatchStatus::Skipped;
            return false;
        }
        if (!textures_.EnsureTexture(dxCommon_, descriptorAllocator_, input.width, input.height, kSlotOutput,
                "RTReflection", "RTReflection_Output", RayTracingOutputViewSet::TextureOptions{})) {
            dispatchInfo_.status = RayTracingDispatchStatus::OutputAllocationFailed;
            return false;
        }
        dispatchInfo_.outputSrvPtr = GetOutputSRV().ptr;

        RTReflectionConstants constants{};
        constants.invViewProj = input.invViewProjection;
        constants.viewPosition = input.viewPosition;
        constants.width = input.width;
        constants.height = input.height;
        constants.intensity = settings_.intensity;
        constants.maxRoughness = settings_.maxRoughness;
        constants.roughnessFade = settings_.roughnessFade;
        constants.maxRayDistance = settings_.maxDistance;
        constants.waterEnabled = input.waterEnabled ? 1u : 0u;
        constants.waterHeight = input.waterHeight;
        constants.waterRegion = { input.waterRegionCenterXZ[0], input.waterRegionCenterXZ[1],
            input.waterRegionHalfExtentXZ[0], input.waterRegionHalfExtentXZ[1] };
        constants.backgroundColor = input.backgroundColor;

        GpuResource& output = GetOutput();
        {
            BarrierBatch batch(cmdList);
            batch.Transition(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        cmdList->SetComputeRootSignature(rootSigMgr_.GetRootSignature());
        ID3D12PipelineState* pipelineState = pipelineState_.Get();
#ifdef CORE_EDITOR
        // 画素デバッガが記録するフレームは記録版で撃つ
        if (RTDebug::IsRecordingRays()) {
            if (ID3D12PipelineState* recordPipelineState = GetRayRecordPipeline()) {
                RTDebug::BeginRayRecordDispatch(cmdList, "物の映り込み", "RTReflection.CS.hlsl");
                pipelineState = recordPipelineState;
            }
        }
#endif
        cmdList->SetPipelineState(pipelineState);
        {
            ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
            binder.Set(bindings_[TraceBind::RTReflectionConstants], dxCommon_->GetUploadRing().AllocateConstants(constants));
            binder.Set(bindings_[TraceBind::RTHitShadingConstants], UploadRTHitShadingConstants(*dxCommon_, input.hitShading));
            binder.Set(bindings_[TraceBind::gScene], asMgr_->GetTLASSRVHandle());
            binder.Set(bindings_[TraceBind::gSceneDepth], input.sceneDepthSRV);
            binder.Set(bindings_[TraceBind::gNormalRoughness], input.normalRoughnessSRV);
            binder.Set(bindings_[TraceBind::gReflectionOutput], textures_.GetUAVHandle(kSlotOutput));
            binder.ValidateBeforeDraw(bindings_);
            cmdList->Dispatch(DivRoundUp(input.width, 8u), DivRoundUp(input.height, 8u), 1);
        }
        {
            BarrierBatch batch(cmdList);
            batch.Transition(output, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        dispatchedThisFrame_ = true;
        dispatchInfo_.status = RayTracingDispatchStatus::Dispatched;
        dispatchInfo_.rayCount = static_cast<uint64_t>(input.width) * static_cast<uint64_t>(input.height);
        return true;
    }

#ifdef CORE_EDITOR
    ID3D12PipelineState* RTReflection::GetRayRecordPipeline()
    {
        if (recordPipelineState_ || recordPipelineFailed_ || !shaderProgramCache_ || !dxCommon_) {
            return recordPipelineState_.Get();
        }
        // 作れなかったら次から試さない
        recordPipelineFailed_ = true;
        const std::wstring path =
            RTDebug::WriteRayRecordShader(shaderProgramCache_->GetCompiler(), L"RTReflection.CS.hlsl");
        if (path.empty()) {
            return nullptr;
        }
        const ShaderProgram* program = shaderProgramCache_->GetOrCreateCompute(path, "RTReflection.Record", L"cs_6_6");
        if (!program) {
            Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "RTReflection: 画素デバッガの記録版をコンパイルできませんでした");
            return nullptr;
        }
        recordPipelineState_ = ComputePipelineUtil::Create(
            dxCommon_->GetDevice(), rootSigMgr_.GetRootSignature(), program->GetCS(), "RTReflection.Record");
        recordPipelineFailed_ = !recordPipelineState_;
        return recordPipelineState_.Get();
    }
#endif
}
