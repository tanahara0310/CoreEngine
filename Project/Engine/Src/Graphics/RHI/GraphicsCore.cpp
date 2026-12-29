#include "pch.h"
#include "Graphics/RHI/GraphicsCore.h"

#include "Graphics/RHI/GraphicsCoreDesc.h"
#include "Graphics/RHI/Device/DeviceManager.h"
#include "Graphics/RHI/Command/CommandQueue.h"
#include "Graphics/RHI/Command/CommandContext.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/Debug/GpuProfileZone.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RHI/Resource/ConstantBufferPool.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/Device/DeviceRemovedHandler.h"
#include "Graphics/RHI/SwapChain/SwapChain.h"
#include "Graphics/RHI/IResizable.h"

#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Profiler/ProfileZone.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <utility>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace CoreEngine
{
    namespace
    {
        constexpr float kMinRenderScale = 0.25f; ///< シーンを描く大きさの割合の下限

        /// @brief 画面の 1 辺の画素数を、描く大きさの画素数へ直す（縮めるときは偶数にそろえる）
        int32_t ScaleToRenderSize(int32_t clientSize, float scale)
        {
            if (scale >= 1.0f) {
                return clientSize;
            }
            return (std::max)(static_cast<int32_t>(std::lround(static_cast<float>(clientSize) * scale)) & ~1, 2);
        }
    }

    // ================================================================
    // ライフサイクル
    // ================================================================

    GraphicsCore::GraphicsCore()
        : deviceManager_(std::make_unique<DeviceManager>())
        , commandQueue_(std::make_unique<CommandQueue>())
        , frameSync_(std::make_unique<FrameSync>())
        , commandContext_(std::make_unique<CommandContext>())
        , deferredRelease_(std::make_unique<DeferredReleaseQueue>())
        , descriptorAllocator_(std::make_unique<DescriptorAllocator>())
        , swapChain_(std::make_unique<SwapChain>())
        , uploadContext_(std::make_unique<UploadContext>())
        , uploadRing_(std::make_unique<UploadRing>())
        , constantBufferPool_(std::make_unique<ConstantBufferPool>())
    {
    }

    GraphicsCore::~GraphicsCore()
    {
        Shutdown();
    }

    void GraphicsCore::Initialize(const GraphicsCoreDesc& desc)
    {
        clientWidth_ = desc.clientWidth;
        clientHeight_ = desc.clientHeight;

        // 初期化順序を守って各管理クラスを初期化
        deviceManager_->Initialize(desc.enableDebugLayer, desc.enableGPUBasedValidation, desc.enableDRED);

        ID3D12Device* device = deviceManager_->GetDevice();
        commandQueue_->Initialize(device);
        GpuProfileZone::Initialize(device, commandQueue_->Get());
        frameSync_->Initialize(device, commandQueue_->Get(), desc.framesInFlight);
        commandContext_->Initialize(device, frameSync_->FramesInFlight());

        descriptorAllocator_->Initialize(device,
            desc.maxSRVDescriptors, desc.maxRTVDescriptors, desc.maxDSVDescriptors);
        descriptorAllocator_->SetDeferredReleaseQueue(deferredRelease_.get());

        // フレーム 0 は EndFrame を経ずに記録が始まるので、ここでシェーダ可視ヒープをバインドする
        commandContext_->BindDescriptorHeap(descriptorAllocator_->GetSRVHeap());

        // アップロード／オフライン生成用の独立コンテキスト（キューだけフレームと共有）
        uploadContext_->Initialize(device, commandQueue_->Get());

        // フレーム内で使い捨てる定数バッファ置き場。スロット数はフレーム数と一致させる。
        // 巻き戻しはコマンドアロケータの Reset と同じ場所で行う（EndFrame 末尾）。
        uploadRing_->Initialize(device, frameSync_->FramesInFlight());
        uploadRing_->Reset(frameSync_->FrameIndex());

        // 長く使う小さな定数バッファの置き場。返した領域は遅延解放キュー経由で GPU 完了後に使い回す
        constantBufferPool_->Initialize(device);
        constantBufferPool_->SetDeferredReleaseQueue(deferredRelease_.get());

        // メインウィンドウのスワップチェーン（バックバッファ取得と RTV 作成まで含む）
        SwapChainDesc swapChainDesc{};
        swapChainDesc.hwnd = desc.hwnd;
        swapChainDesc.width = static_cast<uint32_t>(desc.clientWidth);
        swapChainDesc.height = static_cast<uint32_t>(desc.clientHeight);
        swapChainDesc.debugName = "MainSwapChain";
        if (!swapChain_->Initialize(
                deviceManager_->GetDXGIFactory(),
                commandQueue_->Get(),
                descriptorAllocator_.get(),
                swapChainDesc)) {
            throw std::runtime_error("GraphicsCore: failed to create the main swap chain");
        }

        CORE_PROFILE_APP_INFO(std::format("画面: {}×{}・コマの枠 {}",
            desc.clientWidth, desc.clientHeight, frameSync_->FramesInFlight()));
    }

    void GraphicsCore::Shutdown()
    {
        if (!frameSync_) {
            return;
        }
        // 全 GPU コマンドの完了を待ってから解放する。デバイスロスト時も解放は最後まで進める
        try {
            frameSync_->WaitForGpuIdle();
        } catch (const std::exception& e) {
            Logger::GetInstance().Errorf(LogCategory::Graphics,
                "GraphicsCore::Shutdown: GPU 待ちに失敗しましたが解放を続行します: {}", e.what());
        }
        Logger::GetInstance().Infof(LogCategory::Graphics,
            "GraphicsCore::Shutdown: GPU同期完了。全マネージャーを解放します\n");
        GpuProfileZone::Shutdown();

        // 破棄順序を明示する。UploadContext / DeferredReleaseQueue はキューに紐づくので先に落とす
        if (uploadContext_) {
            uploadContext_->Shutdown();
        }
        uploadContext_.reset();
        uploadRing_.reset();
        if (deferredRelease_) {
            deferredRelease_->ReleaseAll(); // GPU 待ち済みなのでここで捨ててよい
        }
        // プールの本体は残し、以後に返される領域は何もせずに捨てる
        if (constantBufferPool_) {
            constantBufferPool_->Shutdown();
        }
        if (descriptorAllocator_) {
            descriptorAllocator_->SetDeferredReleaseQueue(nullptr);
        }
        deferredRelease_.reset();
        // スワップチェーンは RTV を DescriptorAllocator へ手放すので、アロケータより先に落とす
        if (swapChain_) {
            swapChain_->Shutdown();
        }
        swapChain_.reset();
        descriptorAllocator_.reset();
        if (commandContext_) {
            commandContext_->Shutdown();
        }
        commandContext_.reset();
        frameSync_->Shutdown();
        frameSync_.reset();
        if (commandQueue_) {
            commandQueue_->Shutdown();
        }
        commandQueue_.reset();
        deviceManager_.reset();
    }

    void GraphicsCore::OnWindowResize(int32_t width, int32_t height)
    {
        CORE_PROFILE_ZONE("GraphicsCore::OnWindowResize");
        // 通知先が GetClientWidth() を読むので、先に更新しておく
        clientWidth_ = width;
        clientHeight_ = height;

        // コマンドの実行を待つ（リソースが使用中でないことを保証）
        frameSync_->WaitForGpuIdle();

        // GPU が空になったので、解放待ちのリソースはここで確実に落とせる
        deferredRelease_->Collect(frameSync_->CompletedValue());

        // メインスワップチェーンのリサイズ（RTV は同じスロットへ書き直される）
        if (!swapChain_->Resize(static_cast<uint32_t>(width), static_cast<uint32_t>(height))) {
            throw std::runtime_error("GraphicsCore: failed to resize the main swap chain");
        }

        NotifyResizables();

        CORE_PROFILE_EVENT("窓", std::format("大きさを変えた（{}×{}）", width, height));
        CORE_PROFILE_UNSTEADY_FRAME();

        Logger::GetInstance().Log(
            L"Window Resized: " + std::to_wstring(width) + L"x" + std::to_wstring(height),
            LogLevel::INFO,
            LogCategory::Graphics);
    }

    void GraphicsCore::NotifyResizables()
    {
        // 登録順に通知する（シーン深度 / GBuffer → レンダーターゲット群 の順で作り直される）。
        // 通知先が自分を解除してもよいよう、コピーを回す
        const std::vector<IResizable*> targets = resizables_;
        for (IResizable* resizable : targets) {
            if (resizable) {
                resizable->OnWindowResize(clientWidth_, clientHeight_);
            }
        }
    }

    int32_t GraphicsCore::GetRenderWidth() const noexcept
    {
        return ScaleToRenderSize(clientWidth_, renderScale_);
    }

    int32_t GraphicsCore::GetRenderHeight() const noexcept
    {
        return ScaleToRenderSize(clientHeight_, renderScale_);
    }

    void GraphicsCore::SetRenderScale(float scale)
    {
        const float next = std::clamp(scale, kMinRenderScale, 1.0f);
        if (next == renderScale_) {
            return;
        }
        CORE_PROFILE_ZONE("GraphicsCore::SetRenderScale");
        renderScale_ = next;

        frameSync_->WaitForGpuIdle();
        deferredRelease_->Collect(frameSync_->CompletedValue());
        NotifyResizables();

        CORE_PROFILE_EVENT("窓", std::format("描く大きさを変えた（{}×{}）", GetRenderWidth(), GetRenderHeight()));
        CORE_PROFILE_UNSTEADY_FRAME();
        Logger::GetInstance().Infof(LogCategory::Graphics,
            "描く大きさ: {}x{}（画面 {}x{}）", GetRenderWidth(), GetRenderHeight(), clientWidth_, clientHeight_);
    }

    void GraphicsCore::RegisterResizable(IResizable* resizable)
    {
        if (!resizable) {
            return;
        }
        if (std::find(resizables_.begin(), resizables_.end(), resizable) != resizables_.end()) {
            return; // 二重登録すると同じオブジェクトが 2 回リサイズされる
        }
        resizables_.push_back(resizable);
    }

    void GraphicsCore::UnregisterResizable(IResizable* resizable)
    {
        resizables_.erase(
            std::remove(resizables_.begin(), resizables_.end(), resizable),
            resizables_.end());
    }

    // ================================================================
    // フレームのライフサイクル
    // ================================================================

    FrameContext GraphicsCore::BeginFrame()
    {
        // 前フレームぶんのデバッグレイヤーのメッセージをログへ落とす。
        // 既定ではデバッガの出力ウィンドウにしか出ないため、これが無いと
        // 「他人の環境でだけ落ちる」不具合の証拠がログに一切残らない。
        // デバッグレイヤー無効の構成では即 return するので実質ノーコスト。
        deviceManager_->DrainDebugMessages();

        frameSync_->BeginFrame();

        // 前フレームまでに解放予約されたものを回収する。
        // GPU が到達済みのフェンス値だけを見るのでブロックしない。
        const size_t released = deferredRelease_->Collect(frameSync_->CompletedValue());
#ifdef _DEBUG
        if (released > 0) {
            Logger::GetInstance().Logf(LogLevel::Debug, LogCategory::Graphics, LogSubCategory::Command,
                "DeferredRelease: {} 件解放（残 {} 件・completedFence={}）",
                released, deferredRelease_->PendingCount(), frameSync_->CompletedValue());
        }
#else
        (void)released;
#endif

        // アップロードコンテキストの中間バッファを回収する（GPU 完了済みのぶんだけ）。
        // これを呼ばないと UPLOAD ヒープ（システムメモリ）が解放されず溜まり続ける。
        uploadContext_->ReleaseCompletedResources();

        FrameContext frame;
        frame.frameIndex = frameSync_->FrameIndex();
        frame.frameNumber = frameSync_->FrameNumber();
        frame.cmdList = commandContext_->List();
        return frame;
    }

    void GraphicsCore::EndFrame(UINT syncInterval)
    {
        {
            CORE_PROFILE_ZONE("Submit");
            // 記録終了 → 投入
            if (!commandContext_->Close()) {
                return;
            }
            commandQueue_->Execute(commandContext_->List());

            // 現在のフレームの完了をシグナル（非ブロッキング）
            frameSync_->SignalCurrentFrame();

            // 記録中に預けた解放予約は、このフレームの GPU 作業が終わってから解放する
            deferredRelease_->SealFrame(frameSync_->LastSignaledValue());
        }

        // Present。GPU クラッシュを最初に報告してくる場所なので戻り値を捨てない
        static constexpr UINT kPresentFlags = 0;
        HRESULT presentResult = S_OK;
        {
            CORE_PROFILE_ZONE("Present");
            presentResult = swapChain_->Present(syncInterval, kPresentFlags);
        }
        if (FAILED(presentResult)) {
            // 落ちる直前のメッセージを取りこぼさない（この下の throw で戻ってこない）。
            // デバイスロストの原因になった #921 などはここに出る
            deviceManager_->DrainDebugMessages();
            if (ReportIfDeviceRemoved(deviceManager_->GetDevice(), "GraphicsCore::EndFrame（Present）")) {
                throw std::runtime_error(
                    "GPU device removed at Present (詳細は Graphics ログを参照)");
            }
            Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::SwapChain,
                "Present に失敗しました hr=0x{:08X}（デバイスは生きています）",
                static_cast<uint32_t>(presentResult));
        }

        // ── 次フレームの準備 ──────────────────────────────────
        // ここで Reset まで済ませ、フレーム外でもコマンドリストを記録可能に保つ。
        // スロット番号は FrameSync のものを使う（CurrentBackBufferIndex() は ResizeBuffers で 0 に戻る）
        {
            CORE_PROFILE_ZONE("Wait For Frame Slot");
            frameSync_->AdvanceToNextFrame();
        }
        commandContext_->Begin(frameSync_->FrameIndex(), descriptorAllocator_->GetSRVHeap());
        // 定数リングの巻き戻しはコマンドアロケータの Reset と同じ条件（このスロットの
        // GPU 完了待ちが済んでいること）で成立する。2 つを別の場所に書くと片方だけずれる。
        uploadRing_->Reset(frameSync_->FrameIndex());

        GpuProfileZone::Collect();
        CORE_PROFILE_FRAME();
    }

    FrameSync& GraphicsCore::Frame() const { return *frameSync_; }
    DeferredReleaseQueue& GraphicsCore::DeferredRelease() const { return *deferredRelease_; }

    void GraphicsCore::DeferRelease(Microsoft::WRL::ComPtr<ID3D12Resource> resource)
    {
        // 終了処理の後は GPU の作業が残っていないので、引数のまま手放す
        if (!resource || !deferredRelease_) {
            return;
        }
        deferredRelease_->PushForCurrentFrame(std::move(resource));
    }

    // ================================================================
    // アクセッサ（ヘッダを軽く保つため実装はここに置く）
    // ================================================================

    namespace
    {
        CVar<bool> MeshShaderEnabled{ "r.MeshShader.Enabled", true,
            "メッシュシェーダで描く物（地形の草）を描く。切ると、メッシュシェーダを使えない GPU と同じく描かない" };
    }

    bool GraphicsCore::CanUseMeshShaders() const
    {
        return deviceManager_->IsMeshShaderSupported() && MeshShaderEnabled.Get();
    }

    ID3D12Device* GraphicsCore::GetDevice() const { return deviceManager_->GetDevice(); }
    IDXGIFactory7* GraphicsCore::GetDXGIFactory() const { return deviceManager_->GetDXGIFactory(); }

    ID3D12CommandQueue* GraphicsCore::GetCommandQueue() const { return commandQueue_->Get(); }
    ID3D12GraphicsCommandList* GraphicsCore::GetCommandList() const { return commandContext_->List(); }
    UploadContext* GraphicsCore::GetUploadContext() const { return uploadContext_.get(); }
    UploadRing& GraphicsCore::GetUploadRing() const { return *uploadRing_; }
    ConstantBufferPool& GraphicsCore::GetConstantBufferPool() const { return *constantBufferPool_; }
    void GraphicsCore::WaitForGpuIdle() { frameSync_->WaitForGpuIdle(); }

    SwapChain& GraphicsCore::GetSwapChain() const { return *swapChain_; }

    DescriptorAllocator* GraphicsCore::GetDescriptorAllocator() const { return descriptorAllocator_.get(); }
    ID3D12DescriptorHeap* GraphicsCore::GetSRVHeap() const { return descriptorAllocator_->GetSRVHeap(); }
}
