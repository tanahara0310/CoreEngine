#pragma once

#include <d3d12.h>

namespace CoreEngine
{
    /// @brief 半透明のシェーダが読む画面の色（シェーダーグラフの Scene Color）
    /// @details 水面の前に写した画面の色（SceneColorSnapshot）を差す。前のフレームで半透明が読んでいたら、
    ///          このフレームは半透明を描く前にもう一度写し、水面まで載った色にする。
    class SceneColorRead
    {
    public:
        /// @brief 画面の色を読めないとき（3D の不透明）に差すテクスチャを控える
        void SetFallbackTexture(D3D12_GPU_DESCRIPTOR_HANDLE handle) { fallbackSrv_ = handle; }

        /// @brief フレームの初めに写しの SRV を控え、このフレームで半透明の前に写すかを決める
        void BeginFrame(D3D12_GPU_DESCRIPTOR_HANDLE snapshotSrv);

        /// @brief このフレームで半透明の前に写すか
        bool IsCopyWanted() const { return copyWanted_; }

        /// @brief 半透明のシェーダに差す画面の色（写しが無ければ代わりのテクスチャ）
        /// @details 呼ぶと次のフレームでも半透明の前に写す
        D3D12_GPU_DESCRIPTOR_HANDLE AcquireTransparentReadSRV();

        /// @brief 画面の色を読めない所に差すテクスチャ
        D3D12_GPU_DESCRIPTOR_HANDLE GetFallbackSRV() const { return fallbackSrv_; }

    private:
        D3D12_GPU_DESCRIPTOR_HANDLE snapshotSrv_ = {};
        D3D12_GPU_DESCRIPTOR_HANDLE fallbackSrv_ = {};
        bool requested_ = false;  ///< このフレームで半透明が画面の色を読んだ
        bool copyWanted_ = false; ///< このフレームで半透明の前に写す
    };
}
