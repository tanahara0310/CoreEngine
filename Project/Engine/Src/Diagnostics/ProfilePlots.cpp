#include "pch.h"
#include "ProfilePlots.h"

#ifdef CORE_EDITOR

#include "Diagnostics/EngineStats.h"
#include "EngineSystem/EngineSystem.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Scene/SceneManager.h"
#include "Utility/Profiler/ProfileZone.h"
#include "WinApp/WinApp.h"

#include <Windows.h>

#include <cstdint>
#include <string_view>
#include <type_traits>

namespace CoreEngine
{
#if CORE_TRACY_ENABLED
    namespace
    {
        constexpr const char* kPlotCoreClock = "GPU: コアのクロック（MHz）";
        constexpr const char* kPlotMemoryClock = "GPU: メモリのクロック（MHz）";
        constexpr const char* kPlotTemperature = "GPU: 温度（°C）";
        constexpr const char* kPlotPower = "GPU: 電力（W）";
        constexpr const char* kPlotPState = "GPU: P ステート";
        constexpr const char* kPlotLocalUsed = "VRAM: 使用（ローカル）";
        constexpr const char* kPlotLocalBudget = "VRAM: 予算（ローカル）";
        constexpr const char* kPlotNonLocalUsed = "VRAM: 使用（ノンローカル）";
        constexpr const char* kPlotNonLocalBudget = "VRAM: 予算（ノンローカル）";
        constexpr const char* kPlotDrawCalls = "描画: 描画の数（モデル）";
        constexpr const char* kPlotTriangles = "描画: 三角形の数（モデル）";
        constexpr const char* kPlotUploadRing = "転送: 毎フレームの定数など";
        constexpr const char* kPlotUploadCopies = "転送: 読み込みの写し";
        constexpr const char* kPlotLoading = "読み込み: 読み込み中の数";
        constexpr const char* kPlotForeground = "窓: 前面";

        /// @brief VRAM と GPU の値を聞く間隔
        constexpr auto kSampleInterval = std::chrono::milliseconds(100);

        /// @brief NVIDIA の PCI のベンダーの番号
        constexpr UINT kNvidiaVendorId = 0x10DE;

        /// @brief nvml.dll の関数（関数の形は NVML の公開の形と同じ。列挙は int で渡す）
        struct Nvml
        {
            using Result = int;
            using Device = struct NvmlDeviceOpaque*;
            static constexpr Result kSuccess = 0;
            static constexpr int kClockGraphics = 0;
            static constexpr int kClockMemory = 2;
            static constexpr int kTemperatureGpu = 0;

            HMODULE module = nullptr;
            Result (*init)() = nullptr;
            Result (*shutdown)() = nullptr;
            Result (*getCount)(unsigned int*) = nullptr;
            Result (*getHandle)(unsigned int, Device*) = nullptr;
            Result (*getName)(Device, char*, unsigned int) = nullptr;
            Result (*getClock)(Device, int, unsigned int*) = nullptr;
            Result (*getTemperature)(Device, int, unsigned int*) = nullptr;
            Result (*getPower)(Device, unsigned int*) = nullptr;
            Result (*getPState)(Device, int*) = nullptr;
            Device device = nullptr;
            bool initialized = false;

            /// @brief nvml.dll を読み、名前の合う GPU を選ぶ（読めなければ false）
            bool Open(std::string_view adapterName)
            {
                module = ::LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!module) {
                    wchar_t path[MAX_PATH] = {};
                    const DWORD length = ::ExpandEnvironmentStringsW(L"%ProgramW6432%\\NVIDIA Corporation\\NVSMI\\nvml.dll", path, MAX_PATH);
                    if (length > 0 && length <= MAX_PATH) {
                        module = ::LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
                    }
                }
                if (!module) {
                    return false;
                }
                const auto load = [this](auto& function, const char* name) {
                    function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(::GetProcAddress(module, name));
                    return function != nullptr;
                };
                if (!load(init, "nvmlInit_v2") || !load(shutdown, "nvmlShutdown") || !load(getCount, "nvmlDeviceGetCount_v2")
                    || !load(getHandle, "nvmlDeviceGetHandleByIndex_v2") || !load(getName, "nvmlDeviceGetName")
                    || !load(getClock, "nvmlDeviceGetClockInfo") || !load(getTemperature, "nvmlDeviceGetTemperature")
                    || !load(getPower, "nvmlDeviceGetPowerUsage") || !load(getPState, "nvmlDeviceGetPerformanceState")) {
                    Close();
                    return false;
                }
                if (init() != kSuccess) {
                    Close();
                    return false;
                }
                initialized = true;

                unsigned int count = 0;
                if (getCount(&count) != kSuccess || count == 0) {
                    Close();
                    return false;
                }
                for (unsigned int i = 0; i < count; ++i) {
                    Device candidate = nullptr;
                    if (getHandle(i, &candidate) != kSuccess) {
                        continue;
                    }
                    if (!device) {
                        device = candidate;
                    }
                    char name[96] = {};
                    if (getName(candidate, name, static_cast<unsigned int>(sizeof(name))) == kSuccess && adapterName == name) {
                        device = candidate;
                        break;
                    }
                }
                if (!device) {
                    Close();
                    return false;
                }
                return true;
            }

            void Close()
            {
                if (initialized && shutdown) {
                    shutdown();
                }
                initialized = false;
                device = nullptr;
                if (module) {
                    ::FreeLibrary(module);
                    module = nullptr;
                }
            }
        };

        std::string ToUtf8(const wchar_t* text)
        {
            const int needed = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
            if (needed <= 1) {
                return {};
            }
            std::string utf8(static_cast<size_t>(needed - 1), '\0');
            ::WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), needed, nullptr, nullptr);
            return utf8;
        }
    }

    ProfilePlots::~ProfilePlots()
    {
        Finalize();
    }

    void ProfilePlots::Initialize(EngineSystem* engine)
    {
        engine_ = engine;
        for (const char* name : { kPlotLocalUsed, kPlotLocalBudget, kPlotNonLocalUsed, kPlotNonLocalBudget, kPlotUploadRing, kPlotUploadCopies }) {
            TracyPlotConfig(name, tracy::PlotFormatType::Memory, true, false, 0);
        }
        for (const char* name : { kPlotDrawCalls, kPlotTriangles, kPlotLoading, kPlotForeground, kPlotPState }) {
            TracyPlotConfig(name, tracy::PlotFormatType::Number, true, false, 0);
        }

        GraphicsCore* const graphics = engine_ ? engine_->GetService<GraphicsCore>() : nullptr;
        ID3D12Device* const device = graphics ? graphics->GetDevice() : nullptr;
        IDXGIFactory7* const factory = graphics ? graphics->GetDXGIFactory() : nullptr;
        if (!device || !factory || FAILED(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter_)))) {
            adapter_.Reset();
            return;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter_->GetDesc1(&desc)) && desc.VendorId == kNvidiaVendorId) {
            sensorThread_ = std::jthread(&ProfilePlots::SensorLoop, ToUtf8(desc.Description));
        }
    }

    void ProfilePlots::Finalize()
    {
        if (sensorThread_.joinable()) {
            sensorThread_.request_stop();
            sensorThread_.join();
        }
        adapter_.Reset();
        engine_ = nullptr;
    }

    void ProfilePlots::EndRender()
    {
        GraphicsCore* const graphics = engine_ ? engine_->GetService<GraphicsCore>() : nullptr;
        UploadContext* const upload = graphics ? graphics->GetUploadContext() : nullptr;
        const uint64_t uploadedBytes = upload ? upload->TakeUploadedBytes() : 0;
        if (!CORE_PROFILE_IS_CONNECTED()) {
            return;
        }

        const EngineStats& stats = EngineStats::GetInstance();
        const RenderStats& render = stats.GetRenderStats();
        CORE_PROFILE_PLOT(kPlotDrawCalls, static_cast<int64_t>(render.GetTotalDrawCalls()));
        CORE_PROFILE_PLOT(kPlotTriangles, static_cast<int64_t>(render.totalTriangles));
        if (graphics) {
            CORE_PROFILE_PLOT(kPlotUploadRing, static_cast<int64_t>(graphics->GetUploadRing().BytesUsedThisFrame()));
        }
        CORE_PROFILE_PLOT(kPlotUploadCopies, static_cast<int64_t>(uploadedBytes));

        const SceneManager* const sceneManager = engine_ ? engine_->GetSceneManager() : nullptr;
        const bool sceneLoading = sceneManager && !sceneManager->CanLoadSceneNow();
        CORE_PROFILE_PLOT(kPlotLoading, static_cast<int64_t>(stats.GetResourceCacheStats().loadingResourceCount) + (sceneLoading ? 1 : 0));
        CORE_PROFILE_PLOT(kPlotForeground, static_cast<int64_t>(WinApp::IsAppActive() ? 1 : 0));

        const auto now = std::chrono::steady_clock::now();
        if (now - lastMemoryPlot_ >= kSampleInterval) {
            lastMemoryPlot_ = now;
            PlotVideoMemory();
        }
    }

    void ProfilePlots::PlotVideoMemory()
    {
        if (!adapter_) {
            return;
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO local{};
        if (SUCCEEDED(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))) {
            CORE_PROFILE_PLOT(kPlotLocalUsed, static_cast<int64_t>(local.CurrentUsage));
            CORE_PROFILE_PLOT(kPlotLocalBudget, static_cast<int64_t>(local.Budget));
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO nonLocal{};
        if (SUCCEEDED(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLocal))) {
            CORE_PROFILE_PLOT(kPlotNonLocalUsed, static_cast<int64_t>(nonLocal.CurrentUsage));
            CORE_PROFILE_PLOT(kPlotNonLocalBudget, static_cast<int64_t>(nonLocal.Budget));
        }
    }

    void ProfilePlots::SensorLoop(std::stop_token stop, std::string adapterName)
    {
        Nvml nvml;
        bool tried = false;
        bool opened = false;
        while (!stop.stop_requested()) {
            if (CORE_PROFILE_IS_CONNECTED()) {
                if (!tried) {
                    tried = true;
                    opened = nvml.Open(adapterName);
                }
                if (opened) {
                    unsigned int value = 0;
                    if (nvml.getClock(nvml.device, Nvml::kClockGraphics, &value) == Nvml::kSuccess) {
                        CORE_PROFILE_PLOT(kPlotCoreClock, static_cast<int64_t>(value));
                    }
                    if (nvml.getClock(nvml.device, Nvml::kClockMemory, &value) == Nvml::kSuccess) {
                        CORE_PROFILE_PLOT(kPlotMemoryClock, static_cast<int64_t>(value));
                    }
                    if (nvml.getTemperature(nvml.device, Nvml::kTemperatureGpu, &value) == Nvml::kSuccess) {
                        CORE_PROFILE_PLOT(kPlotTemperature, static_cast<int64_t>(value));
                    }
                    if (nvml.getPower(nvml.device, &value) == Nvml::kSuccess) {
                        CORE_PROFILE_PLOT(kPlotPower, static_cast<double>(value) / 1000.0);
                    }
                    int pState = 0;
                    if (nvml.getPState(nvml.device, &pState) == Nvml::kSuccess && pState >= 0 && pState < 32) {
                        CORE_PROFILE_PLOT(kPlotPState, static_cast<int64_t>(pState));
                    }
                }
            }
            std::this_thread::sleep_for(kSampleInterval);
        }
        nvml.Close();
    }
#else
    ProfilePlots::~ProfilePlots() = default;
    void ProfilePlots::Initialize(EngineSystem* engine) { engine_ = engine; }
    void ProfilePlots::Finalize() {}
    void ProfilePlots::EndRender() {}
    void ProfilePlots::PlotVideoMemory() {}
    void ProfilePlots::SensorLoop(std::stop_token, std::string) {}
#endif
}

#endif // CORE_EDITOR
