#include "pch.h"
#include "CompositionCanvas.h"

#include <iterator>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "dxgi.lib")

namespace CoreEngine
{
    namespace
    {
        using Microsoft::WRL::ComPtr;

        constexpr DXGI_FORMAT kPixelFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
        constexpr UINT kBufferCount = 3;
        constexpr UINT kMaxQueuedFrames = 2; // 画面に出る前に描いておける枚数
        constexpr float kPixelsPerInch = 96.0f;
    }

    bool CompositionCanvas::Initialize(HWND hwnd, uint32_t width, uint32_t height)
    {
        if (width == 0 || height == 0) {
            return false;
        }
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.ReleaseAndGetAddressOf()))) {
            return false;
        }
        return (CreateDevice(D3D_DRIVER_TYPE_HARDWARE) && CreateSwapChain(hwnd, width, height))
            || (CreateDevice(D3D_DRIVER_TYPE_WARP) && CreateSwapChain(hwnd, width, height));
    }

    bool CompositionCanvas::CreateDevice(D3D_DRIVER_TYPE driverType)
    {
        constexpr D3D_FEATURE_LEVEL kLevels[] = {
            D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
        };
        return SUCCEEDED(D3D11CreateDevice(nullptr, driverType, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                   kLevels, static_cast<UINT>(std::size(kLevels)), D3D11_SDK_VERSION,
                   d3dDevice_.ReleaseAndGetAddressOf(), nullptr, nullptr))
            && SUCCEEDED(d3dDevice_.As(&dxgiDevice_))
            && SUCCEEDED(dxgiDevice_->SetMaximumFrameLatency(kMaxQueuedFrames))
            && SUCCEEDED(factory_->CreateDevice(dxgiDevice_.Get(), device_.ReleaseAndGetAddressOf()))
            && SUCCEEDED(device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context_.ReleaseAndGetAddressOf()));
    }

    bool CompositionCanvas::CreateSwapChain(HWND hwnd, uint32_t width, uint32_t height)
    {
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> dxgiFactory;
        if (FAILED(dxgiDevice_->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) {
            return false;
        }

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = kPixelFormat;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = kBufferCount;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISurface> surface;
        if (FAILED(dxgiFactory->CreateSwapChainForComposition(dxgiDevice_.Get(), &desc, nullptr, swapChain_.ReleaseAndGetAddressOf()))
            || FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) {
            return false;
        }

        const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(kPixelFormat, D2D1_ALPHA_MODE_PREMULTIPLIED), kPixelsPerInch, kPixelsPerInch);
        if (FAILED(context_->CreateBitmapFromDxgiSurface(surface.Get(), &properties, screen_.ReleaseAndGetAddressOf()))) {
            return false;
        }
        context_->SetDpi(kPixelsPerInch, kPixelsPerInch);
        context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        return SUCCEEDED(DCompositionCreateDevice(dxgiDevice_.Get(), IID_PPV_ARGS(compositionDevice_.ReleaseAndGetAddressOf())))
            && SUCCEEDED(compositionDevice_->CreateTargetForHwnd(hwnd, TRUE, compositionTarget_.ReleaseAndGetAddressOf()))
            && SUCCEEDED(compositionDevice_->CreateVisual(compositionVisual_.ReleaseAndGetAddressOf()))
            && SUCCEEDED(compositionVisual_->SetContent(swapChain_.Get()))
            && SUCCEEDED(compositionTarget_->SetRoot(compositionVisual_.Get()))
            && SUCCEEDED(compositionDevice_->Commit());
    }

    ID2D1DeviceContext* CompositionCanvas::BeginDraw()
    {
        context_->SetTarget(screen_.Get());
        context_->BeginDraw();
        return context_.Get();
    }

    bool CompositionCanvas::EndDraw()
    {
        const HRESULT drawn = context_->EndDraw();
        context_->SetTarget(nullptr);
        return SUCCEEDED(drawn) && SUCCEEDED(swapChain_->Present(1, 0));
    }

    ComPtr<ID2D1Bitmap1> CompositionCanvas::CreateLayer(uint32_t width, uint32_t height) const
    {
        const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(kPixelFormat, D2D1_ALPHA_MODE_PREMULTIPLIED), kPixelsPerInch, kPixelsPerInch);
        ComPtr<ID2D1Bitmap1> layer;
        if (FAILED(context_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, &properties, &layer))) {
            return nullptr;
        }
        return layer;
    }
}
