#include "pch.h"
#include "RemoteFrameCapture.h"
#include "RemoteCommandSupport.h"

#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/PostEffectNames.h"
#include "Graphics/PostEffect/FullScreen.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Debug/GpuProfileZone.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/SwapChain/SwapChain.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/String/Utf8.h"
#include "WinApp/WinApp.h"
#include "externals/DirectXTex/DirectXTex.h"

#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <stdexcept>
#include <system_error>

namespace CoreEngine::Editor
{
    namespace
    {
        /// @brief ゲームの画面を描き直す先の形と大きさ
        constexpr DXGI_FORMAT kGameFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        constexpr uint32_t kGameWidth = static_cast<uint32_t>(WinApp::kReferenceWidth);
        constexpr uint32_t kGameHeight = static_cast<uint32_t>(WinApp::kReferenceHeight);
    }

    void RemoteFrameCapture::Initialize(GraphicsCore* graphics, PostEffectManager* postEffects)
    {
        graphics_ = graphics;
        postEffects_ = postEffects;
    }

    void RemoteFrameCapture::Finalize()
    {
        CancelAll();
        gameRtv_.Reset();
        if (graphics_ && gameTarget_) {
            graphics_->DeferRelease(Microsoft::WRL::ComPtr<ID3D12Resource>(gameTarget_.Get()));
        }
        gameTarget_.Release();
        graphics_ = nullptr;
        postEffects_ = nullptr;
    }

    uint64_t RemoteFrameCapture::Request(Target target, std::filesystem::path file)
    {
        Job job;
        job.id = nextId_++;
        job.target = target;
        job.file = std::move(file);
        jobs_.push_back(std::move(job));
        return jobs_.back().id;
    }

    std::optional<RemoteFrameCapture::Result> RemoteFrameCapture::TakeResult(uint64_t id)
    {
        const auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const Job& job) { return job.id == id; });
        if (it == jobs_.end() || it->stage != Stage::Finished) {
            return std::nullopt;
        }
        Result result = std::move(it->result);
        jobs_.erase(it);
        return result;
    }

    void RemoteFrameCapture::Cancel(uint64_t id)
    {
        const auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const Job& job) { return job.id == id; });
        if (it == jobs_.end()) {
            return;
        }
        ReleaseReadback(*it);
        jobs_.erase(it);
    }

    void RemoteFrameCapture::CancelAll()
    {
        for (Job& job : jobs_) {
            ReleaseReadback(job);
        }
        jobs_.clear();
    }

    void RemoteFrameCapture::Record(ID3D12GraphicsCommandList* cmdList)
    {
        for (Job& job : jobs_) {
            if (job.stage == Stage::Requested) {
                RecordJob(cmdList, job);
            }
        }
    }

    void RemoteFrameCapture::AfterPresent()
    {
        if (!graphics_) {
            return;
        }
        for (Job& job : jobs_) {
            if (job.stage == Stage::Recorded) {
                job.fence = graphics_->Frame().LastSignaledValue();
                job.stage = Stage::Submitted;
            }
        }
    }

    void RemoteFrameCapture::Complete()
    {
        if (!graphics_) {
            return;
        }
        const uint64_t completed = graphics_->Frame().CompletedValue();
        for (Job& job : jobs_) {
            if (job.stage == Stage::Submitted && completed >= job.fence) {
                WritePng(job);
                job.readback.Reset();
                job.stage = Stage::Finished;
            }
        }
    }

    void RemoteFrameCapture::RecordJob(ID3D12GraphicsCommandList* cmdList, Job& job)
    {
        bool recorded = false;
        if (!cmdList || !graphics_ || !graphics_->GetDevice()) {
            job.result.message = "描画の準備ができていません";
        } else if (job.target == Target::Window) {
            recorded = RecordWindow(cmdList, job);
        } else {
            recorded = RecordGame(cmdList, job);
        }
        job.stage = recorded ? Stage::Recorded : Stage::Finished;
    }

    bool RemoteFrameCapture::RecordWindow(ID3D12GraphicsCommandList* cmdList, Job& job)
    {
        SwapChain& swapChain = graphics_->GetSwapChain();
        if (!swapChain.IsValid()) {
            job.result.message = "窓のバックバッファがありません";
            return false;
        }
        GpuResource& backBuffer = swapChain.BackBuffer(swapChain.CurrentBackBufferIndex());
        if (!backBuffer) {
            job.result.message = "窓のバックバッファがありません";
            return false;
        }
        const D3D12_RESOURCE_STATES before = backBuffer.State();
        Barrier::Transition(cmdList, backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
        const bool copied = CopyToReadback(cmdList, backBuffer.Get(), job);
        Barrier::Transition(cmdList, backBuffer, before);
        return copied;
    }

    bool RemoteFrameCapture::RecordGame(ID3D12GraphicsCommandList* cmdList, Job& job)
    {
        const D3D12_GPU_DESCRIPTOR_HANDLE source = postEffects_ ? postEffects_->GetFinalDisplayTextureHandle()
                                                                : D3D12_GPU_DESCRIPTOR_HANDLE{};
        FullScreen* const fullScreen = postEffects_ ? postEffects_->GetEffect<FullScreen>(PostEffectNames::FullScreen) : nullptr;
        if (source.ptr == 0 || !fullScreen) {
            job.result.message = "ゲームの画面がまだありません";
            return false;
        }
        if (!EnsureGameTarget()) {
            job.result.message = "ゲームの画面を描き直す先を作れませんでした";
            return false;
        }

        GpuProfileZone gpuZone(cmdList, "RemoteFrameCapture");
        Barrier::Transition(cmdList, gameTarget_, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = gameRtv_.Cpu();
        cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        constexpr float kClearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        cmdList->ClearRenderTargetView(rtv, kClearColor, 0, nullptr);

        D3D12_VIEWPORT viewport{};
        viewport.Width = static_cast<float>(kGameWidth);
        viewport.Height = static_cast<float>(kGameHeight);
        viewport.MaxDepth = 1.0f;
        cmdList->RSSetViewports(1, &viewport);
        const D3D12_RECT scissor{ 0, 0, static_cast<LONG>(kGameWidth), static_cast<LONG>(kGameHeight) };
        cmdList->RSSetScissorRects(1, &scissor);
        fullScreen->DrawToBackBuffer(source);

        Barrier::Transition(cmdList, gameTarget_, D3D12_RESOURCE_STATE_COPY_SOURCE);
        return CopyToReadback(cmdList, gameTarget_.Get(), job);
    }

    bool RemoteFrameCapture::CopyToReadback(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* source, Job& job)
    {
        const D3D12_RESOURCE_DESC desc = source->GetDesc();
        UINT64 totalBytes = 0;
        graphics_->GetDevice()->GetCopyableFootprints(&desc, 0, 1, 0, &job.footprint, nullptr, nullptr, &totalBytes);
        try {
            job.readback = ResourceFactory::CreateBufferResource(graphics_->GetDevice(), static_cast<size_t>(totalBytes),
                D3D12_HEAP_TYPE_READBACK);
        } catch (const std::exception&) {
            job.readback.Reset();
        }
        if (!job.readback) {
            job.result.message = "読み戻し用のバッファを作れませんでした";
            return false;
        }

        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = job.readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = job.footprint;
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = source;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.SubresourceIndex = 0;
        cmdList->CopyTextureRegion(&destination, 0, 0, 0, &from, nullptr);

        job.result.width = static_cast<uint32_t>(desc.Width);
        job.result.height = desc.Height;
        return true;
    }

    bool RemoteFrameCapture::EnsureGameTarget()
    {
        if (gameTarget_) {
            return true;
        }
        if (gameTargetFailed_ || !graphics_->GetDescriptorAllocator()) {
            return false;
        }

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = kGameWidth;
        desc.Height = kGameHeight;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = kGameFormat;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = kGameFormat;
        clear.Color[3] = 1.0f;
        try {
            gameTarget_.Reset(ResourceFactory::CreateTextureResource(graphics_->GetDevice(), desc,
                D3D12_RESOURCE_STATE_COPY_SOURCE, &clear), D3D12_RESOURCE_STATE_COPY_SOURCE);
        } catch (const std::exception&) {
            gameTarget_.Release();
        }
        if (!gameTarget_) {
            gameTargetFailed_ = true;
            return false;
        }

        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = kGameFormat;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        DescriptorAllocator& descriptors = *graphics_->GetDescriptorAllocator();
        gameRtv_ = UniqueDescriptor(descriptors, descriptors.CreateRTV(gameTarget_.Get(), rtvDesc, "RemoteFrameCapture"));
        return true;
    }

    void RemoteFrameCapture::WritePng(Job& job)
    {
        const UINT rowPitch = job.footprint.Footprint.RowPitch;
        const uint32_t height = job.footprint.Footprint.Height;
        const D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(rowPitch) * height };
        void* mapped = nullptr;
        if (FAILED(job.readback->Map(0, &readRange, &mapped)) || !mapped) {
            job.result.message = "読み戻し用のバッファを読めませんでした";
            return;
        }

        DirectX::Image image{};
        image.width = job.footprint.Footprint.Width;
        image.height = height;
        image.format = job.footprint.Footprint.Format;
        image.rowPitch = rowPitch;
        image.slicePitch = static_cast<size_t>(rowPitch) * height;
        image.pixels = static_cast<uint8_t*>(mapped);

        std::error_code error;
        std::filesystem::create_directories(job.file.parent_path(), error);
        const HRESULT hr = DirectX::SaveToWICFile(image, DirectX::WIC_FLAGS_FORCE_SRGB,
            DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), job.file.c_str(), &GUID_WICPixelFormat24bppBGR);

        const D3D12_RANGE written{ 0, 0 };
        job.readback->Unmap(0, &written);

        if (FAILED(hr)) {
            job.result.message = std::format("PNG を書けませんでした（0x{:08X}）: {}",
                static_cast<uint32_t>(hr), WideToUtf8(job.file.wstring()));
            return;
        }
        job.result.success = true;
        job.result.file = job.file;
    }

    void RemoteFrameCapture::ReleaseReadback(Job& job)
    {
        if (job.readback && graphics_) {
            graphics_->DeferRelease(std::move(job.readback));
        }
        job.readback.Reset();
    }

    namespace
    {
        std::filesystem::path DefaultCaptureFile(std::string_view target, uint64_t serial)
        {
            const std::chrono::zoned_time local{ std::chrono::current_zone(),
                std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now()) };
            const std::string name = std::format("{}-{:%Y%m%d-%H%M%S}-{}.png", target, local, serial);
            return ProjectPaths::Resolve("Application/Saved/RemoteCaptures") / Utf8ToWide(name);
        }
    }

    RemoteOutcome RunCapture(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string targetName = args.String("target", "game");
        const std::string pathText = args.String("path");
        const double timeoutSec = args.Number("timeoutSec", 10.0);
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }

        RemoteFrameCapture::Target target = RemoteFrameCapture::Target::Game;
        if (targetName == "window") {
            target = RemoteFrameCapture::Target::Window;
        } else if (targetName != "game") {
            return RemoteReply::Fail(std::format("target は game か window です（{}）", targetName));
        }
        RemoteFrameCapture* const capture = context.capture;
        if (!capture) {
            return RemoteReply::Fail("撮る準備ができていません");
        }

        static uint64_t serial = 0;
        std::filesystem::path file;
        if (pathText.empty()) {
            file = DefaultCaptureFile(targetName, ++serial);
        } else {
            file = std::filesystem::path(Utf8ToWide(pathText));
            if (file.is_relative()) {
                file = ProjectPaths::ProjectRoot() / file;
            }
        }
        file = file.lexically_normal();
        if (_wcsicmp(file.extension().c_str(), L".png") != 0) {
            return RemoteReply::Fail("path は .png で終わるファイルにしてください");
        }

        const uint64_t id = capture->Request(target, file);
        return RemoteOutcome::Wait(
            [capture, id, targetName]() -> std::optional<RemoteReply> {
                std::optional<RemoteFrameCapture::Result> result = capture->TakeResult(id);
                if (!result) {
                    return std::nullopt;
                }
                if (!result->success) {
                    return RemoteReply::Fail(result->message);
                }
                return RemoteReply::Ok({
                    { "target", targetName },
                    { "path", WideToUtf8(result->file.wstring()) },
                    { "width", result->width },
                    { "height", result->height },
                });
            },
            timeoutSec,
            "時間内に撮れませんでした（窓を最小化していると描かないので撮れません）",
            [capture, id] { capture->Cancel(id); });
    }
}
