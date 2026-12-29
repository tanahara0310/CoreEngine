#include "pch.h"
#include "DlssUpscaler.h"

#include "EngineSystem/EngineVersion.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#if __has_include("DLSS/include/nvsdk_ngx.h")
#define CORE_HAS_DLSS 1
#pragma warning(push, 0)
#include "DLSS/include/nvsdk_ngx.h"
#include "DLSS/include/nvsdk_ngx_defs.h"
#include "DLSS/include/nvsdk_ngx_helpers.h"
#include "DLSS/include/nvsdk_ngx_params.h"
#pragma warning(pop)
#ifdef _DEBUG
#pragma comment(lib, "nvsdk_ngx_s_dbg.lib")
#else
#pragma comment(lib, "nvsdk_ngx_s.lib")
#endif
#else
#define CORE_HAS_DLSS 0
#endif

namespace CoreEngine
{
#if CORE_HAS_DLSS
    namespace
    {
        /// NVIDIA のドライバーがエンジンを見分ける番号
        constexpr const char* kNgxProjectId = "6d1f2c0e-52a7-4c38-9b1e-0c7be3f4a915";

        /// @brief 広げる倍率に合う DLSS の設定を選ぶ
        NVSDK_NGX_PerfQuality_Value SelectQuality(uint32_t renderWidth, uint32_t outputWidth)
        {
            const float ratio = static_cast<float>(outputWidth) / static_cast<float>(renderWidth);
            if (ratio < 1.05f) {
                return NVSDK_NGX_PerfQuality_Value_DLAA;
            }
            if (ratio < 1.6f) {
                return NVSDK_NGX_PerfQuality_Value_MaxQuality;
            }
            return ratio < 1.85f ? NVSDK_NGX_PerfQuality_Value_Balanced : NVSDK_NGX_PerfQuality_Value_MaxPerf;
        }

        void NVSDK_CONV WriteNgxLog(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
        {
            Logger::GetInstance().Infof(LogCategory::Graphics, "NGX: {}", message);
        }
    }

    struct DlssUpscaler::Impl {
        GraphicsCore* graphics = nullptr;
        NVSDK_NGX_Parameter* parameters = nullptr;
        NVSDK_NGX_Handle* feature = nullptr;
        uint32_t renderWidth = 0;
        uint32_t renderHeight = 0;
        uint32_t outputWidth = 0;
        uint32_t outputHeight = 0;
        bool isStarted = false;
        bool isAvailable = false;

        void ReleaseFeature()
        {
            if (feature) {
                graphics->WaitForGpuIdle();
                NVSDK_NGX_D3D12_ReleaseFeature(feature);
                feature = nullptr;
            }
        }

        /// @brief 絵の大きさに合わせて、DLSS の作業用の記憶を用意する
        bool EnsureFeature(ID3D12GraphicsCommandList* cmdList, const Input& input)
        {
            if (feature && renderWidth == input.renderWidth && renderHeight == input.renderHeight
                && outputWidth == input.outputWidth && outputHeight == input.outputHeight) {
                return true;
            }
            ReleaseFeature();
            renderWidth = input.renderWidth;
            renderHeight = input.renderHeight;
            outputWidth = input.outputWidth;
            outputHeight = input.outputHeight;

            NVSDK_NGX_Parameter_SetUI(parameters, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                NVSDK_NGX_DLSS_Hint_Render_Preset_K);
            NVSDK_NGX_Parameter_SetUI(parameters, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                NVSDK_NGX_DLSS_Hint_Render_Preset_K);
            NVSDK_NGX_Parameter_SetUI(parameters, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                NVSDK_NGX_DLSS_Hint_Render_Preset_K);
            NVSDK_NGX_Parameter_SetUI(parameters, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                NVSDK_NGX_DLSS_Hint_Render_Preset_M);

            NVSDK_NGX_DLSS_Create_Params create{};
            create.Feature.InWidth = renderWidth;
            create.Feature.InHeight = renderHeight;
            create.Feature.InTargetWidth = outputWidth;
            create.Feature.InTargetHeight = outputHeight;
            create.Feature.InPerfQualityValue = SelectQuality(renderWidth, outputWidth);
            create.InFeatureCreateFlags =
                NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
            const NVSDK_NGX_Result result = NGX_D3D12_CREATE_DLSS_EXT(cmdList, 1, 1, &feature, parameters, &create);
            if (NVSDK_NGX_FAILED(result)) {
                feature = nullptr;
                isAvailable = false;
                Logger::GetInstance().Warnf(LogCategory::Graphics,
                    "DLSS: {}x{} → {}x{} の用意に失敗しました（0x{:08x}）。別の方式に切り替えます",
                    renderWidth, renderHeight, outputWidth, outputHeight, static_cast<uint32_t>(result));
                return false;
            }
            return true;
        }
    };

    std::filesystem::path DlssUpscaler::FindDll()
    {
        std::array<wchar_t, MAX_PATH * 4> exePath{};
        const DWORD length = ::GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        std::filesystem::path dll = std::filesystem::path(std::wstring(exePath.data(), length)).parent_path()
            / ProjectPaths::kBinariesFolder / kDllName;
        std::error_code error;
        return std::filesystem::is_regular_file(dll, error) ? dll : std::filesystem::path{};
    }

    DlssUpscaler::DlssUpscaler() : impl_(std::make_unique<Impl>()) {}

    DlssUpscaler::~DlssUpscaler()
    {
        if (!impl_->isStarted) {
            return;
        }
        impl_->ReleaseFeature();
        if (impl_->parameters) {
            NVSDK_NGX_D3D12_DestroyParameters(impl_->parameters);
        }
        NVSDK_NGX_D3D12_Shutdown1(impl_->graphics->GetDevice());
    }

    bool DlssUpscaler::Initialize(GraphicsCore* graphics)
    {
        impl_->graphics = graphics;
        Logger& logger = Logger::GetInstance();

        const std::filesystem::path binaries = FindDll().parent_path();
        std::error_code error;
        if (binaries.empty()) {
            logger.Infof(LogCategory::Graphics, "DLSS: nvngx_dlss.dll が無いので使いません");
            return false;
        }
        const std::filesystem::path dataFolder = ProjectPaths::Intermediate("Dlss");
        std::filesystem::create_directories(dataFolder, error);

        const wchar_t* const searchPaths[] = { binaries.c_str() };
        NVSDK_NGX_FeatureCommonInfo info{};
        info.PathListInfo.Path = searchPaths;
        info.PathListInfo.Length = 1;
        info.LoggingInfo.LoggingCallback = &WriteNgxLog;
        info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
        info.LoggingInfo.DisableOtherLoggingSinks = true;
        NVSDK_NGX_Result result = NVSDK_NGX_D3D12_Init_with_ProjectID(kNgxProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM,
            kEngineVersion, dataFolder.c_str(), graphics->GetDevice(), &info);
        if (NVSDK_NGX_FAILED(result)) {
            logger.Infof(LogCategory::Graphics,
                "DLSS: この GPU かドライバーでは使えません（0x{:08x}）", static_cast<uint32_t>(result));
            return false;
        }
        impl_->isStarted = true;

        result = NVSDK_NGX_D3D12_GetCapabilityParameters(&impl_->parameters);
        int isSupported = 0;
        if (NVSDK_NGX_SUCCEED(result)) {
            NVSDK_NGX_Parameter_GetI(
                impl_->parameters, NVSDK_NGX_Parameter_SuperSampling_Available, &isSupported);
        }
        if (!isSupported) {
            int needsDriver = 0;
            if (impl_->parameters) {
                NVSDK_NGX_Parameter_GetI(
                    impl_->parameters, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
            }
            logger.Infof(LogCategory::Graphics, "DLSS: {}",
                needsDriver ? "ドライバーが古いので使えません" : "この GPU では使えません");
            return false;
        }
        impl_->isAvailable = true;
        logger.Infof(LogCategory::Graphics, "DLSS: 使えます");
        return true;
    }

    bool DlssUpscaler::IsAvailable() const
    {
        return impl_->isAvailable;
    }

    bool DlssUpscaler::Execute(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        if (!impl_->isAvailable || !impl_->EnsureFeature(cmdList, input)) {
            return false;
        }
        NVSDK_NGX_D3D12_DLSS_Eval_Params eval{};
        eval.Feature.pInColor = input.color;
        eval.Feature.pInOutput = input.output;
        eval.pInDepth = input.depth;
        eval.pInMotionVectors = input.motion;
        eval.pInExposureTexture = input.exposure;
        eval.InJitterOffsetX = input.jitterPixels.x;
        eval.InJitterOffsetY = input.jitterPixels.y;
        eval.InRenderSubrectDimensions = { input.renderWidth, input.renderHeight };
        eval.InReset = input.isHistoryLost ? 1 : 0;
        eval.InMVScaleX = static_cast<float>(input.renderWidth);
        eval.InMVScaleY = static_cast<float>(input.renderHeight);
        const NVSDK_NGX_Result result =
            NGX_D3D12_EVALUATE_DLSS_EXT(cmdList, impl_->feature, impl_->parameters, &eval);

        ID3D12DescriptorHeap* const heaps[] = { impl_->graphics->GetSRVHeap() };
        cmdList->SetDescriptorHeaps(1, heaps);

        if (NVSDK_NGX_FAILED(result)) {
            impl_->isAvailable = false;
            Logger::GetInstance().Warnf(LogCategory::Graphics,
                "DLSS: 計算に失敗しました（0x{:08x}）。別の方式に切り替えます", static_cast<uint32_t>(result));
            return false;
        }
        return true;
    }

    void DlssUpscaler::ReleaseFeature()
    {
        impl_->ReleaseFeature();
    }
#else
    struct DlssUpscaler::Impl {};

    std::filesystem::path DlssUpscaler::FindDll() { return {}; }
    DlssUpscaler::DlssUpscaler() = default;
    DlssUpscaler::~DlssUpscaler() = default;

    bool DlssUpscaler::Initialize(GraphicsCore*)
    {
        Logger::GetInstance().Infof(LogCategory::Graphics, "DLSS: SDK の無いビルドなので使いません");
        return false;
    }

    bool DlssUpscaler::IsAvailable() const { return false; }
    bool DlssUpscaler::Execute(ID3D12GraphicsCommandList*, const Input&) { return false; }
    void DlssUpscaler::ReleaseFeature() {}
#endif
}
