#pragma once

#ifdef CORE_EDITOR

#include "Graphics/RHI/Command/FrameSync.h"
#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace CoreEngine
{
    class GraphicsCore;
    class PostEffectManager;

    /// @brief Tracy の記録へ、フレームごとのゲームの画面の小さな写真を送る
    /// @details プロファイラーが Tracy のパラメータ「画面写真を撮る」を入れている間だけ、エディタの UI を除いたゲームの画面を
    ///          kWidth×kHeight へ縮めて読み戻し用のバッファへ写し、同じコマの枠が戻ってきたフレームで Tracy へ送る。
    ///          つながりが切れたら撮るのをやめる。
    class FrameImageCapture
    {
    public:
        static constexpr uint32_t kWidth = 320;
        static constexpr uint32_t kHeight = 180;

        FrameImageCapture() = default;
        ~FrameImageCapture() = default;
        FrameImageCapture(const FrameImageCapture&) = delete;
        FrameImageCapture& operator=(const FrameImageCapture&) = delete;

        /// @brief Tracy のパラメータを登録する
        void Initialize(GraphicsCore* graphics, PostEffectManager* postEffects);

        /// @brief 描き先と読み戻し用のバッファを手放す（GPU の完了を待った後に呼ぶ）
        void Finalize();

        /// @brief コマの枠が戻ってきたフレームの描画の初めに呼び、その枠で撮った写真を送る
        void SendCompleted(uint32_t frameIndex);

        /// @brief ゲームの画面を描き終えた後に呼び、縮めた写真を読み戻し用のバッファへ写す命令を積む
        void Record(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex);

    private:
        /// @brief Tracy のパラメータが変わったときに Tracy のスレッドから呼ばれる
        static void OnParameter(void* data, uint32_t index, int32_t value);

        /// @brief 描き先と読み戻し用のバッファを、まだ無ければ作る
        bool EnsureResources();

        struct Slot
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            uint64_t frame = 0;
            bool pending = false;
        };

        GraphicsCore* graphics_ = nullptr;
        PostEffectManager* postEffects_ = nullptr;
        GpuResource target_;
        UniqueDescriptor rtv_;
        std::array<Slot, kMaxFramesInFlight> slots_{};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint_{};
        bool resourcesFailed_ = false;
        uint64_t frameCounter_ = 0;
        std::atomic<bool> requested_{ false };
    };
}

#endif // CORE_EDITOR
