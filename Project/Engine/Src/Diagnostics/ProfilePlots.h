#pragma once

#ifdef CORE_EDITOR

#include <chrono>
#include <dxgi1_4.h>
#include <string>
#include <thread>
#include <wrl/client.h>

namespace CoreEngine
{
    class EngineSystem;

    /// @brief Tracy のグラフの行へ、GPU のクロックと温度・VRAM・描画の数・転送の量・読み込み中の数・前面かを送る
    /// @details Tracy の画面がつないでいる間だけ送る。GPU のクロック・温度・電力・P ステートは NVIDIA の GPU だけで、
    ///          ドライバの nvml.dll を実行時に読み、別のスレッドで 0.1 秒ごとに聞く。VRAM は 0.1 秒ごと、ほかは毎フレーム送る。
    class ProfilePlots
    {
    public:
        ProfilePlots() = default;
        ~ProfilePlots();
        ProfilePlots(const ProfilePlots&) = delete;
        ProfilePlots& operator=(const ProfilePlots&) = delete;

        /// @brief グラフの書式を決め、GPU のアダプタを引き、NVIDIA の GPU なら GPU の値を聞くスレッドを立てる
        void Initialize(EngineSystem* engine);

        /// @brief GPU の値を聞くスレッドを止める
        void Finalize();

        /// @brief 描画を積み終えた後に毎フレーム呼ぶ
        void EndRender();

    private:
        /// @brief VRAM の使用量と予算を送る
        void PlotVideoMemory();

        /// @brief GPU のクロック・温度・電力・P ステートを、つないでいる間 0.1 秒ごとに聞いて送る
        static void SensorLoop(std::stop_token stop, std::string adapterName);

        EngineSystem* engine_ = nullptr;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
        std::chrono::steady_clock::time_point lastMemoryPlot_{};
        std::jthread sensorThread_;
    };
}

#endif // CORE_EDITOR
