#include "pch.h"
#include "Upscaler.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Upscaling/Upscaling.h"
#include "Math/IntegerMath.h"
#include "Utility/FrameRate/Time.h"

#include <cmath>
#include <iterator>
#include <numbers>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 8; ///< Upscaling のシェーダの numthreads と同じ値

        constexpr float kCutDistance = 10.0f; ///< 1 フレームでこれより遠くへ動いたら、場面が変わったとみなす [m]
        constexpr float kCutDegrees = 45.0f;  ///< 1 フレームでこれより大きく向きが変わったら、場面が変わったとみなす [度]

        /// @brief UpscaleMotion.CS.hlsl の MotionConstants
        struct MotionConstants {
            Matrix4x4 backgroundToPrevious{};
            Vector2 jitterDelta{};
            float exposureScale = 1.0f;
            float padding = 0.0f;
        };
        constexpr Cb::Field kMotionConstantsFields[] = {
            CB_FIELD(MotionConstants, backgroundToPrevious),
            CB_FIELD(MotionConstants, jitterDelta), CB_FIELD(MotionConstants, exposureScale),
            CB_FIELD(MotionConstants, padding),
        };
        CB_VERIFY_LAYOUT(MotionConstants, kMotionConstantsFields);

        /// @brief UpscaleDebug.CS.hlsl の DebugConstants
        struct DebugConstants {
            uint32_t mode = 0;
            uint32_t hasPrevious = 0;
            Vector2 jitterDeltaUV{};
        };
        constexpr Cb::Field kDebugConstantsFields[] = {
            CB_FIELD(DebugConstants, mode), CB_FIELD(DebugConstants, hasPrevious),
            CB_FIELD(DebugConstants, jitterDeltaUV),
        };
        CB_VERIFY_LAYOUT(DebugConstants, kDebugConstantsFields);

        namespace StretchBind {
            enum Slot : size_t { gInput, gOutput, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "gInput",  ShaderBindingType::SRV, BindingUsage::Required },
                { "gOutput", ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace MotionBind {
            enum Slot : size_t { MotionConstants, gSceneDepth, gMotionVector, gOutput, gExposure, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "MotionConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",     ShaderBindingType::SRV, BindingUsage::Required },
                { "gMotionVector",   ShaderBindingType::SRV, BindingUsage::Required },
                { "gOutput",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gExposure",       ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace DebugBind {
            enum Slot : size_t { DebugConstants, gColor, gPreviousColor, gMotion, gOutput, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "DebugConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gColor",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gPreviousColor", ShaderBindingType::SRV, BindingUsage::Required },
                { "gMotion",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gOutput",        ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief カメラの前の向き（ワールド）
        Vector3 ForwardOf(const ViewInfo& view)
        {
            return { view.viewMatrix.m[0][2], view.viewMatrix.m[1][2], view.viewMatrix.m[2][2] };
        }

        /// @brief 行列から、向きの変換だけを取り出す
        Matrix4x4 RotationOf(const Matrix4x4& view)
        {
            Matrix4x4 rotation = view;
            rotation.m[3][0] = rotation.m[3][1] = rotation.m[3][2] = 0.0f;
            return rotation;
        }

        /// @brief 限りなく遠い所（空）の、今の NDC を前フレームのクリップ座標へ移す行列を作る
        /// @details カメラの位置は関わらない。遠い点の位置に戻さず、向きだけで求める
        /// @param jitterDelta 今と前の、描く位置のずらしの差（NDC）
        Matrix4x4 MakeBackgroundReprojection(const Matrix4x4& view, const Matrix4x4& projection,
            const Matrix4x4& previousView, const Matrix4x4& previousProjection, const Vector2& jitterDelta)
        {
            const bool isPerspective = projection.m[2][3] != 0.0f && previousProjection.m[2][3] != 0.0f;
            if (!isPerspective) {
                Matrix4x4 shift = MathCore::Matrix::Identity();
                shift.m[2][0] = -jitterDelta.x;
                shift.m[2][1] = -jitterDelta.y;
                return shift;
            }
            Matrix4x4 toViewRay = MathCore::Matrix::Identity();
            toViewRay.m[0][0] = 1.0f / projection.m[0][0];
            toViewRay.m[1][1] = 1.0f / projection.m[1][1];
            toViewRay.m[2][0] = -projection.m[2][0] / projection.m[0][0];
            toViewRay.m[2][1] = -projection.m[2][1] / projection.m[1][1];
            Matrix4x4 toPreviousClip = MathCore::Matrix::Identity();
            toPreviousClip.m[0][0] = previousProjection.m[0][0];
            toPreviousClip.m[1][1] = previousProjection.m[1][1];
            toPreviousClip.m[2][0] = previousProjection.m[2][0];
            toPreviousClip.m[2][1] = previousProjection.m[2][1];
            return toViewRay * MathCore::Matrix::Transpose(RotationOf(view)) * RotationOf(previousView) * toPreviousClip;
        }

        /// @brief まわりの 4 画素を混ぜて読むサンプラー（画面の外は端の画素になる）
        SamplerConfig MakeLinearClampSampler()
        {
            SamplerConfig config;
            config.filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            config.addressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            return config;
        }
    }

    bool Upscaler::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        if (!graphics || !shaderPrograms) {
            return false;
        }
        graphics_ = graphics;
        shaderPrograms_ = shaderPrograms;
        ID3D12Device* const device = graphics->GetDevice();
        RootSignatureConfig config;
        config.ConfigureSampler("gLinearClamp", MakeLinearClampSampler());
        isInitialized_ = stretchPass_.Create(device, *shaderPrograms,
            L"Engine/Assets/Shaders/Upscaling/UpscaleStretch.CS.hlsl", "UpscaleStretch", config,
            StretchBind::kDecls, StretchBind::Count)
            && debugPass_.Create(device, *shaderPrograms,
                L"Engine/Assets/Shaders/Upscaling/UpscaleDebug.CS.hlsl", "UpscaleDebug", config,
                DebugBind::kDecls, DebugBind::Count)
            && motionPass_.Create(device, *shaderPrograms,
                L"Engine/Assets/Shaders/Upscaling/UpscaleMotion.CS.hlsl", "UpscaleMotion", RootSignatureConfig{},
                MotionBind::kDecls, MotionBind::Count)
            && UavTexture::Create(device, *graphics->GetDescriptorAllocator(), exposure_,
                UavTexture::MakeDesc(1, 1, 1, DXGI_FORMAT_R32_FLOAT),
                exposureSrv_, "UpscaleExposureSRV", exposureUav_, "UpscaleExposureUAV");
        return isInitialized_;
    }

    bool Upscaler::PrepareDlss()
    {
        return isInitialized_ && (dlss_.IsAvailable() || dlss_.Initialize(graphics_));
    }

    void Upscaler::ReleaseUnused()
    {
        if (Upscaling::GetActiveMethod() != UpscaleMethod::DLSS) {
            dlss_.ReleaseFeature();
        }
        if (Upscaling::GetActiveMethod() != UpscaleMethod::FSR) {
            fsr_.ReleaseTextures();
        }
    }

    bool Upscaler::NeedsMotion()
    {
        return Upscaling::IsTemporal()
            || static_cast<UpscaleDebugView>(UpscaleCVars::DebugView.Get()) != UpscaleDebugView::None;
    }

    void Upscaler::WriteMotion(ID3D12GraphicsCommandList* cmdList, const MotionInput& input)
    {
        const ViewInfo& view = *input.view;
        const FrameState current{
            view.viewMatrix, view.projection, view.position, ForwardOf(view), view.jitterNdc, view.nearZ,
            view.farZ, input.scene, input.frameNumber };

        const bool isRequested = Upscaling::ConsumeResetRequest();
        const float cutCos = std::cos(kCutDegrees * std::numbers::pi_v<float> / 180.0f);
        isHistoryLost_ = isRequested || !previous_ || previous_->frameNumber + 1 != current.frameNumber
            || previous_->scene != current.scene || Length(current.position - previous_->position) > kCutDistance
            || Dot(current.forward, previous_->forward) < cutCos;
        const FrameState& previous = isHistoryLost_ ? current : *previous_;
        jitterDeltaNdc_ = { current.jitterNdc.x - previous.jitterNdc.x, current.jitterNdc.y - previous.jitterNdc.y };

        MotionConstants constants;
        constants.backgroundToPrevious = MakeBackgroundReprojection(
            view.viewMatrix, view.projection, previous.viewMatrix, previous.projection, jitterDeltaNdc_);
        constants.jitterDelta = jitterDeltaNdc_;
        constants.exposureScale = input.exposureScale;

        Barrier::Transition(cmdList, exposure_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        motionPass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = motionPass_.bindings;
        binder.Set(table[MotionBind::MotionConstants], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[MotionBind::gSceneDepth], input.depth);
        binder.Set(table[MotionBind::gMotionVector], input.motionVector);
        binder.Set(table[MotionBind::gOutput], input.output);
        binder.Set(table[MotionBind::gExposure], exposureUav_.gpuHandle);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(input.width, kGroupSize), DivRoundUp(input.height, kGroupSize), 1);

        Barrier::Transition(cmdList, exposure_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        renderWidth_ = input.width;
        renderHeight_ = input.height;
        previous_ = current;
    }

    bool Upscaler::ExecuteDlss(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        if (!previous_ || !input.colorResource || !input.depthResource || !input.motionResource
            || !input.outputResource) {
            return false;
        }
        DlssUpscaler::Input dlss;
        dlss.color = input.colorResource;
        dlss.depth = input.depthResource;
        dlss.motion = input.motionResource;
        dlss.exposure = exposure_.Get();
        dlss.output = input.outputResource;
        dlss.renderWidth = renderWidth_;
        dlss.renderHeight = renderHeight_;
        dlss.outputWidth = input.outputWidth;
        dlss.outputHeight = input.outputHeight;
        dlss.jitterPixels = GetJitterPixels();
        dlss.isHistoryLost = isHistoryLost_;
        if (dlss_.Execute(cmdList, dlss)) {
            return true;
        }
        Upscaling::DisableDlss();
        return false;
    }

    Vector2 Upscaler::GetJitterPixels() const
    {
        // NDC の y は画面の y と逆向き
        return previous_ ? Vector2{ previous_->jitterNdc.x * 0.5f * static_cast<float>(renderWidth_),
                               previous_->jitterNdc.y * -0.5f * static_cast<float>(renderHeight_) }
                         : Vector2{};
    }

    bool Upscaler::ExecuteFsr(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        if (!previous_ || (!fsr_.IsInitialized() && !fsr_.Initialize(graphics_, shaderPrograms_))) {
            return false;
        }
        FsrUpscaler::Input fsr;
        fsr.color = input.color;
        fsr.depth = input.depth;
        fsr.motion = input.motion;
        fsr.exposure = exposureSrv_.gpuHandle;
        fsr.output = input.output;
        fsr.renderWidth = renderWidth_;
        fsr.renderHeight = renderHeight_;
        fsr.outputWidth = input.outputWidth;
        fsr.outputHeight = input.outputHeight;
        fsr.jitterPixels = GetJitterPixels();
        fsr.projectionScale = { previous_->projection.m[0][0], previous_->projection.m[1][1] };
        fsr.nearZ = previous_->nearZ;
        fsr.farZ = previous_->farZ;
        fsr.deltaTime = Time::UnscaledDeltaTime();
        fsr.sharpness = UpscaleCVars::Sharpness.Get();
        fsr.isHistoryLost = isHistoryLost_;
        return fsr_.Execute(cmdList, fsr);
    }

    void Upscaler::DrawDebugView(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        DebugConstants constants;
        constants.mode = static_cast<uint32_t>(UpscaleCVars::DebugView.Get());
        constants.hasPrevious = (!isHistoryLost_ && input.previousColor.ptr != 0) ? 1u : 0u;
        // NDC の y は画面の y と逆向き
        constants.jitterDeltaUV = { jitterDeltaNdc_.x * -0.5f, jitterDeltaNdc_.y * 0.5f };

        debugPass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = debugPass_.bindings;
        binder.Set(table[DebugBind::DebugConstants], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[DebugBind::gColor], input.color);
        binder.Set(table[DebugBind::gPreviousColor], input.previousColor.ptr != 0 ? input.previousColor : input.color);
        binder.Set(table[DebugBind::gMotion], input.motion);
        binder.Set(table[DebugBind::gOutput], input.output);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(input.outputWidth, kGroupSize), DivRoundUp(input.outputHeight, kGroupSize), 1);
    }

    void Upscaler::Execute(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        if (input.motion.ptr != 0
            && static_cast<UpscaleDebugView>(UpscaleCVars::DebugView.Get()) != UpscaleDebugView::None) {
            DrawDebugView(cmdList, input);
            return;
        }
        const UpscaleMethod method = Upscaling::GetActiveMethod();
        if ((method == UpscaleMethod::DLSS && ExecuteDlss(cmdList, input))
            || (method == UpscaleMethod::FSR && ExecuteFsr(cmdList, input))) {
            return;
        }

        stretchPass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = stretchPass_.bindings;
        binder.Set(table[StretchBind::gInput], input.color);
        binder.Set(table[StretchBind::gOutput], input.output);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(input.outputWidth, kGroupSize), DivRoundUp(input.outputHeight, kGroupSize), 1);
    }
}
