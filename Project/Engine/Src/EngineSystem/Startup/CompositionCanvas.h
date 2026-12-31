#pragma once
#include <Windows.h>
#include <cstdint>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace CoreEngine
{
    /// @brief 窓の全面に Direct2D で描くための描画先
    /// @details 描いた絵は透明度ごと画面に合成されるので、透けている所には後ろの窓が見える。
    ///          窓は WS_EX_NOREDIRECTIONBITMAP を付けて作る。
    class CompositionCanvas {
    public:
        /// @brief 描画先を作る（GPU で描けなければ CPU で描く）
        /// @param width  描画先の幅（画素）
        /// @param height 描画先の高さ（画素）
        /// @return どちらでも作れなければ false
        bool Initialize(HWND hwnd, uint32_t width, uint32_t height);

        /// @brief 1 コマを描き始める（描く先は画面になっている）
        ID2D1DeviceContext* BeginDraw();

        /// @brief 描き終えて画面へ出す（画面の書き換えに合わせて待つ）
        /// @return デバイスが失われて描けなくなっていれば false
        bool EndDraw();

        /// @brief 画面とは別に描いておく透明な絵を作る（作れなければ nullptr）
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> CreateLayer(uint32_t width, uint32_t height) const;

        ID2D1Factory1* GetFactory() const { return factory_.Get(); }
        ID2D1DeviceContext* GetContext() const { return context_.Get(); }
        ID2D1Bitmap1* GetScreen() const { return screen_.Get(); }

    private:
        bool CreateDevice(D3D_DRIVER_TYPE driverType);
        bool CreateSwapChain(HWND hwnd, uint32_t width, uint32_t height);

        Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
        Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDevice_;
        Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
        Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
        Microsoft::WRL::ComPtr<ID2D1Device> device_;
        Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> screen_;
        Microsoft::WRL::ComPtr<IDCompositionDevice> compositionDevice_;
        Microsoft::WRL::ComPtr<IDCompositionTarget> compositionTarget_;
        Microsoft::WRL::ComPtr<IDCompositionVisual> compositionVisual_;
    };
}
