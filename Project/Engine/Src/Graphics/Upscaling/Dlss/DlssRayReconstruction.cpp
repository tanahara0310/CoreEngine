#include "pch.h"
#include "DlssRayReconstruction.h"

#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Upscaling/Dlss/DlssUpscaler.h"
#include "Graphics/Upscaling/Dlss/NgxCommon.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
#if CORE_HAS_DLSS_RR
    struct DlssRayReconstruction::Impl {
        GraphicsCore* graphics = nullptr;
        NVSDK_NGX_Parameter* parameters = nullptr;
        NVSDK_NGX_Handle* feature = nullptr;
        Size size{};
        bool isAvailable = false;
        bool isFirstFrame = true; ///< 用意してから、まだ 1 回も計算していないか

        void Release()
        {
            if (feature) {
                graphics->WaitForGpuIdle();
                NVSDK_NGX_D3D12_ReleaseFeature(feature);
                feature = nullptr;
            }
        }
    };

    std::filesystem::path DlssRayReconstruction::FindDll()
    {
        const std::filesystem::path dlss = DlssUpscaler::FindDll();
        if (dlss.empty()) {
            return {};
        }
        std::filesystem::path dll = dlss.parent_path() / kDllName;
        std::error_code error;
        return std::filesystem::is_regular_file(dll, error) ? dll : std::filesystem::path{};
    }

    DlssRayReconstruction::DlssRayReconstruction() : impl_(std::make_unique<Impl>()) {}

    DlssRayReconstruction::~DlssRayReconstruction()
    {
        impl_->Release();
    }

    bool DlssRayReconstruction::Initialize(GraphicsCore* graphics, NVSDK_NGX_Parameter* parameters)
    {
        impl_->graphics = graphics;
        impl_->parameters = parameters;
        Logger& logger = Logger::GetInstance();
        if (!graphics || !parameters) {
            return false;
        }
        if (FindDll().empty()) {
            logger.Infof(LogCategory::Graphics, "DLSS RR: nvngx_dlssd.dll が無いので使いません");
            return false;
        }
        int isSupported = 0;
        NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &isSupported);
        if (!isSupported) {
            int needsDriver = 0;
            NVSDK_NGX_Parameter_GetI(
                parameters, NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &needsDriver);
            logger.Infof(LogCategory::Graphics, "DLSS RR: {}",
                needsDriver ? "ドライバーが古いので使えません" : "この GPU では使えません");
            return false;
        }
        impl_->isAvailable = true;
        logger.Infof(LogCategory::Graphics, "DLSS RR: 使えます");
        return true;
    }

    bool DlssRayReconstruction::IsAvailable() const
    {
        return impl_->isAvailable;
    }

    bool DlssRayReconstruction::Prepare(const Size& size)
    {
        Impl& d = *impl_;
        if (!d.isAvailable) {
            return false;
        }
        if (d.feature && d.size == size) {
            return true;
        }
        d.Release();
        d.size = size;
        d.isFirstFrame = true;

        NVSDK_NGX_DLSSD_Create_Params create{};
        create.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
        create.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
        create.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
        create.InWidth = size.renderWidth;
        create.InHeight = size.renderHeight;
        create.InTargetWidth = size.outputWidth;
        create.InTargetHeight = size.outputHeight;
        create.InPerfQualityValue = Ngx::SelectQuality(size.renderWidth, size.outputWidth);
        create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;

        NVSDK_NGX_Result result = NVSDK_NGX_Result_Fail;
        {
            UploadContext::ScopedRecording recording = d.graphics->GetUploadContext()->BeginRecording();
            if (recording.IsValid()) {
                result = NGX_D3D12_CREATE_DLSSD_EXT(recording.List(), 1, 1, &d.feature, d.parameters, &create);
            }
        }
        if (NVSDK_NGX_FAILED(result)) {
            d.feature = nullptr;
            d.isAvailable = false;
            Logger::GetInstance().Warnf(LogCategory::Graphics,
                "DLSS RR: {}x{} → {}x{} の用意に失敗しました（0x{:08x}）。今のざらつき取りに戻します",
                size.renderWidth, size.renderHeight, size.outputWidth, size.outputHeight,
                static_cast<uint32_t>(result));
            return false;
        }
        Logger::GetInstance().Infof(LogCategory::Graphics, "DLSS RR: {}x{} → {}x{} で動かします",
            size.renderWidth, size.renderHeight, size.outputWidth, size.outputHeight);
        return true;
    }

    bool DlssRayReconstruction::Execute(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        Impl& d = *impl_;
        if (!d.isAvailable || !d.feature) {
            return false;
        }
        // NGX は行列を書き換え可能なポインタで受け取る
        Matrix4x4 worldToView = input.worldToView;
        Matrix4x4 viewToClip = input.viewToClip;

        NVSDK_NGX_D3D12_DLSSD_Eval_Params eval{};
        eval.pInDiffuseAlbedo = input.diffuseAlbedo;
        eval.pInSpecularAlbedo = input.specularAlbedo;
        eval.pInNormals = input.normalRoughness;
        eval.pInRoughness = input.normalRoughness;
        eval.pInColor = input.color;
        eval.pInOutput = input.output;
        eval.pInDepth = input.depth;
        eval.pInMotionVectors = input.motion;
        eval.InJitterOffsetX = input.jitterPixels.x;
        eval.InJitterOffsetY = input.jitterPixels.y;
        eval.InRenderSubrectDimensions = { d.size.renderWidth, d.size.renderHeight };
        eval.InReset = (input.isHistoryLost || d.isFirstFrame) ? 1 : 0;
        eval.InMVScaleX = static_cast<float>(d.size.renderWidth);
        eval.InMVScaleY = static_cast<float>(d.size.renderHeight);
        eval.pInSpecularHitDistance = input.specularDistance;
        eval.pInWorldToViewMatrix = &worldToView.m[0][0];
        eval.pInViewToClipMatrix = &viewToClip.m[0][0];
        const NVSDK_NGX_Result result = NGX_D3D12_EVALUATE_DLSSD_EXT(cmdList, d.feature, d.parameters, &eval);

        ID3D12DescriptorHeap* const heaps[] = { d.graphics->GetSRVHeap() };
        cmdList->SetDescriptorHeaps(1, heaps);

        if (NVSDK_NGX_FAILED(result)) {
            d.isAvailable = false;
            Logger::GetInstance().Warnf(LogCategory::Graphics,
                "DLSS RR: 計算に失敗しました（0x{:08x}）。次のフレームから今のざらつき取りに戻します",
                static_cast<uint32_t>(result));
            return false;
        }
        d.isFirstFrame = false;
        return true;
    }

    void DlssRayReconstruction::Release()
    {
        impl_->Release();
    }
#else
    struct DlssRayReconstruction::Impl {};

    std::filesystem::path DlssRayReconstruction::FindDll() { return {}; }
    DlssRayReconstruction::DlssRayReconstruction() = default;
    DlssRayReconstruction::~DlssRayReconstruction() = default;
    bool DlssRayReconstruction::Initialize(GraphicsCore*, NVSDK_NGX_Parameter*) { return false; }
    bool DlssRayReconstruction::IsAvailable() const { return false; }
    bool DlssRayReconstruction::Prepare(const Size&) { return false; }
    bool DlssRayReconstruction::Execute(ID3D12GraphicsCommandList*, const Input&) { return false; }
    void DlssRayReconstruction::Release() {}
#endif
}
