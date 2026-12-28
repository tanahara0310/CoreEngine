#include "pch.h"
#include "DecalRenderer.h"

#include "Camera/View/ViewInfo.h"
#include "Camera/View/ViewRays.h"
#include "Graphics/Decal/DecalCVars.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/IntegerMath.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace CoreEngine
{
    namespace
    {
        constexpr const wchar_t* kShaderPath = L"Engine/Assets/Shaders/Decal/DecalApply.CS.hlsl";
        constexpr const char* kShaderName = "DecalApply";
        constexpr uint32_t kGroupSize = 8; ///< シェーダのスレッドグループの 1 辺 [画素]

        constexpr float kMinSize = 1.0e-4f;       ///< これより薄い箱は貼らない [m]
        constexpr float kDistanceFade = 0.2f;     ///< 見える距離の手前で薄くする幅（距離に対する割合）
        constexpr float kMinFadeDegrees = 0.1f;   ///< 角度で薄くする幅の下限 [度]

        namespace Bind {
            enum Slot : size_t {
                DecalConstants, gSceneDepth, gMotionVector, gDecals, gAlbedoAO, gNormalRoughness, gEmissiveMetallic, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DecalConstants",    ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gMotionVector",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gDecals",           ShaderBindingType::SRV, BindingUsage::Required },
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

        float CosDegrees(float degrees)
        {
            return std::cos(degrees * std::numbers::pi_v<float> / 180.0f);
        }

        /// @brief 行列の列（ワールドの位置と掛けると、箱のローカル座標の 1 成分になる）
        Vector3 GetColumn(const Matrix4x4& matrix, int column)
        {
            return { matrix.m[0][column], matrix.m[1][column], matrix.m[2][column] };
        }

        /// @brief 見た目の値を GPU へ渡す形にする
        void FillLook(const DecalDraw& draw, const DescriptorAllocator& descriptors, DecalGpu::Instance& instance)
        {
            const DecalLook& look = *draw.look;
            const DecalDocument& document = look.document;
            const auto indexOf = [&](D3D12_GPU_DESCRIPTOR_HANDLE srv) {
                return srv.ptr != 0 ? descriptors.GetSRVHeapIndex(srv) : DecalGpu::kNoTexture;
            };
            instance.color = Vector3{ document.color.x, document.color.y, document.color.z } * draw.color;
            instance.opacity = draw.opacity * document.color.w;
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

            const int32_t cellCount = document.GetCellCount();
            const int32_t cell = ((draw.cell % cellCount) + cellCount) % cellCount;
            instance.cellScale = { 1.0f / document.columns, 1.0f / document.rows };
            instance.cellOffset = { static_cast<float>(cell % document.columns) * instance.cellScale.x,
                static_cast<float>(cell / document.columns) * instance.cellScale.y };

            const float fadeEnd = std::clamp(document.fadeEndDegrees, kMinFadeDegrees, 90.0f);
            instance.fadeEndCos = CosDegrees(fadeEnd);
            instance.fadeStartCos = CosDegrees(std::clamp(document.fadeStartDegrees, 0.0f, fadeEnd - kMinFadeDegrees));
        }
    }

    bool DecalRenderer::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = graphics;
        if (!graphics_ || !shaderPrograms) {
            return false;
        }
        Logger& log = Logger::GetInstance();
        // 絵をヒープの中の番号で引く
        const ShaderProgram* const program = shaderPrograms->GetOrCreateCompute(kShaderPath, kShaderName, L"cs_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "DecalRenderer: {} をコンパイルできませんでした", kShaderName);
            return false;
        }

        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);
        config.ConfigureSampler("gDecalSampler", MakeSampler());
        const auto result = rootSignature_.Build(graphics_->GetDevice(), program->GetReflection(), config);
        if (!result.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "DecalRenderer: ルートシグネチャを作れませんでした: {}", result.errorMessage);
            return false;
        }
        try {
            bindings_ = BindingTable::Resolve(program->GetReflection(), Bind::kDecls, std::size(Bind::kDecls), kShaderName);
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "DecalRenderer: シェーダーの結線が宣言と合いません: {}", e.what());
            return false;
        }
        pipeline_ = ComputePipelineUtil::Create(
            graphics_->GetDevice(), rootSignature_.GetRootSignature(), program->GetCS(), kShaderName);
        if (!pipeline_) {
            return false;
        }
        instances_.Initialize(*graphics_, kMaxVisible, "Decal_Instances");
        isInitialized_ = true;
        return true;
    }

    bool DecalRenderer::Select(const ViewInfo& view, std::span<const DecalDraw> draws)
    {
        visible_.clear();
        if (!isInitialized_) {
            return false;
        }

        struct Candidate {
            const DecalDraw* draw;
            float distanceFade;
        };
        std::vector<Candidate> candidates;
        candidates.reserve(draws.size());
        const float distanceScale = DecalCVars::DistanceScale.Get();
        for (const DecalDraw& draw : draws) {
            const Vector3 halfX = draw.world.GetAxisX() * (0.5f * draw.size.x);
            const Vector3 halfY = draw.world.GetAxisY() * (0.5f * draw.size.y);
            const Vector3 halfZ = draw.world.GetAxisZ() * (0.5f * draw.size.z);
            const float lengthX = Length(halfX);
            const float lengthY = Length(halfY);
            const float lengthZ = Length(halfZ);
            if (!draw.look || draw.opacity <= 0.0f || (std::min)({ lengthX, lengthY, lengthZ }) < 0.5f * kMinSize) {
                continue;
            }
            const float radius = std::sqrt(lengthX * lengthX + lengthY * lengthY + lengthZ * lengthZ);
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
            candidates.push_back({ &draw,
                (std::min)((visibleDistance - distance) / (kDistanceFade * visibleDistance), 1.0f) });
        }
        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
            return a.draw->order != b.draw->order ? a.draw->order < b.draw->order : a.draw->sequence < b.draw->sequence;
        });
        if (candidates.size() > kMaxVisible) {
            candidates.resize(kMaxVisible);
        }

        const DescriptorAllocator& descriptors = *graphics_->GetDescriptorAllocator();
        visible_.reserve(candidates.size());
        for (const Candidate& candidate : candidates) {
            const DecalDraw& draw = *candidate.draw;
            // ワールドの位置を、箱のローカル座標へ直す行列
            const Matrix4x4 toLocal = MathCore::Matrix::Inverse(draw.world);
            const auto setAxis = [&](int column, float size, Vector3& axis, float& offset) {
                const Vector3 row = GetColumn(toLocal, column);
                axis = row * (1.0f / size);
                offset = (Dot(view.position, row) + toLocal.m[3][column]) / size;
            };
            DecalGpu::Instance instance;
            setAxis(0, draw.size.x, instance.boxX, instance.boxOffsetX);
            setAxis(1, draw.size.y, instance.boxY, instance.boxOffsetY);
            setAxis(2, draw.size.z, instance.boxZ, instance.boxOffsetZ);
            instance.forward = Normalize(draw.world.GetAxisZ());
            FillLook(draw, descriptors, instance);
            instance.opacity *= candidate.distanceFade;
            visible_.push_back(instance);
        }
        return !visible_.empty();
    }

    void DecalRenderer::Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const DecalTargets& targets)
    {
        if (!isInitialized_ || !cmdList || visible_.empty() || targets.width == 0 || targets.height == 0) {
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

        cmdList->SetComputeRootSignature(rootSignature_.GetRootSignature());
        cmdList->SetPipelineState(pipeline_.Get());
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        binder.Set(bindings_[Bind::DecalConstants], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(bindings_[Bind::gSceneDepth], targets.sceneDepth);
        binder.Set(bindings_[Bind::gMotionVector], targets.motionVector);
        binder.Set(bindings_[Bind::gDecals], instances_.Srv());
        binder.Set(bindings_[Bind::gAlbedoAO], targets.albedoAO);
        binder.Set(bindings_[Bind::gNormalRoughness], targets.normalRoughness);
        binder.Set(bindings_[Bind::gEmissiveMetallic], targets.emissiveMetallic);
        binder.ValidateBeforeDraw(bindings_);
        cmdList->Dispatch(DivRoundUp(targets.width, kGroupSize), DivRoundUp(targets.height, kGroupSize), 1);
    }
}
