#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Math/MathCore.h"

#include <array>
#include <cstdint>
#include <d3d12.h>
#include <initializer_list>
#include <string>
#include <wrl.h>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;

    /// @brief AMD の FSR 3.1（小さく描いた絵を何枚も重ねて、画面の大きさに戻す計算）を呼ぶ
    /// @details シェーダは配られている物をそのまま使い、絵の用意と順番だけをここで組む。どの GPU でも動く
    class FsrUpscaler
    {
    public:
        /// @brief 1 回の計算に渡す物（絵は NON_PIXEL_SHADER_RESOURCE か UNORDERED_ACCESS にしておく）
        struct Input {
            D3D12_GPU_DESCRIPTOR_HANDLE color{};    ///< 小さく描いたシーンの絵（SRV。露出を掛ける前）
            D3D12_GPU_DESCRIPTOR_HANDLE depth{};    ///< シーンの深度（SRV）
            D3D12_GPU_DESCRIPTOR_HANDLE motion{};   ///< 前フレームの位置 - 今の位置（SRV。UV の差）
            D3D12_GPU_DESCRIPTOR_HANDLE exposure{}; ///< 露出の倍率を書いた 1 画素の絵（SRV）
            D3D12_GPU_DESCRIPTOR_HANDLE output{};   ///< 画面の大きさの絵（UAV）
            uint32_t renderWidth = 0;
            uint32_t renderHeight = 0;
            uint32_t outputWidth = 0;
            uint32_t outputHeight = 0;
            Vector2 jitterPixels{};    ///< 描く位置のずらし [描く大きさの画素]
            Vector2 projectionScale{}; ///< 射影行列の、横と縦の拡大率
            float nearZ = 0.1f;
            float farZ = 1000.0f;
            float deltaTime = 0.0f;     ///< 前フレームからの実時間 [秒]
            float sharpness = 0.0f;     ///< 仕上げでくっきりさせる強さ（0〜1）
            bool isHistoryLost = false; ///< 前の絵を捨てるか
        };

        /// @brief シェーダを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief 絵を画面の大きさへ直す
        /// @return 書けたら true
        bool Execute(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 作業用の絵を手放す（次に Execute を呼んだときに作り直す）
        void ReleaseTextures();

    private:
        /// @brief 計算の工程（この順に走らせる）
        enum Pass : size_t {
            PrepareInputs,         ///< 動きと奥行きを、手前の物の側へ広げる
            LumaPyramid,           ///< 明るさの平均と、奥行きの縮小を作る
            ShadingChangePyramid,  ///< 前の絵との明るさの差を、縮小しながら集める
            ShadingChange,         ///< 明るさが大きく変わった所を見つける
            PrepareReactivity,     ///< 前の絵を信じない所を決める
            LumaInstability,       ///< ちらつく所を見つける
            Accumulate,            ///< 前の絵に重ねて、画面の大きさで書く
            Sharpen,               ///< くっきりさせる
            PassCount
        };

        /// @brief 作業用の絵
        enum Image : size_t {
            Accumulation0, Accumulation1, ///< 重ねた枚数
            Luma0, Luma1,                 ///< 明るさ
            LumaHistory0, LumaHistory1,   ///< 4 フレーム分の明るさ
            Upscaled0, Upscaled1,         ///< 重ねた絵
            Intermediate,                 ///< 奥行き（遠い側）と、ちらつきの強さが使い回す
            DilatedReactiveMasks,
            DilatedDepth,
            DilatedMotionVectors,
            ReconstructedDepth, ///< 前フレームから見た、いちばん手前の奥行き
            ShadingChangeMask,
            SpdMips, ///< 縮小した絵（ミップの全段）
            FarthestDepthMip1,
            NewLocks,
            SpdAtomic,
            FrameInfo, ///< 明るさの平均
            NoReactivity, ///< 印を付けない所だけの 1 画素の絵
            ImageCount
        };

        static constexpr uint32_t kSpdMipCount = 6; ///< シェーダが書くミップの段数

        struct Texture {
            GpuResource resource;
            DescriptorHandle srv;
            DescriptorHandle uav;
        };

        /// @brief シェーダの名前と、つなぐ物
        struct Bound {
            const char* name;
            D3D12_GPU_DESCRIPTOR_HANDLE handle;
        };

        /// @brief 作業用の絵を、描く大きさと画面の大きさに合わせて用意する
        bool EnsureTextures(const Input& input);
        bool CreateImage(Image image, const char* name, DXGI_FORMAT format, uint32_t width, uint32_t height,
            uint32_t mipLevels = 1);

        /// @brief 絵を決まった値で埋める
        void Clear(ID3D12GraphicsCommandList* cmdList, Image image, const std::array<float, 4>& value);

        /// @brief 工程を 1 つ走らせる
        /// @param reads 読む作業用の絵（名前, 絵）
        /// @param writes 書く作業用の絵（名前, 絵）
        /// @param others 外から渡された絵と定数（名前, 場所）
        void Run(ID3D12GraphicsCommandList* cmdList, Pass pass,
            std::initializer_list<std::pair<const char*, Image>> reads,
            std::initializer_list<std::pair<const char*, Image>> writes,
            std::initializer_list<Bound> others, uint32_t groupsX, uint32_t groupsY);

        GraphicsCore* graphics_ = nullptr;
        std::array<ComputePass, PassCount> passes_;
        std::array<Texture, ImageCount> images_;
        std::array<DescriptorHandle, kSpdMipCount> spdMipUavs_;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> clearHeap_; ///< 埋める命令に渡す、シェーダから見えない UAV の並び
        UINT clearHandleSize_ = 0;

        D3D12_GPU_VIRTUAL_ADDRESS constants_ = 0; ///< 今の Execute が使う定数
        D3D12_GPU_VIRTUAL_ADDRESS spdConstants_ = 0;
        D3D12_GPU_VIRTUAL_ADDRESS sharpenConstants_ = 0;

        uint32_t renderWidth_ = 0; ///< 作業用の絵を作ったときの大きさ
        uint32_t renderHeight_ = 0;
        uint32_t outputWidth_ = 0;
        uint32_t outputHeight_ = 0;
        uint32_t frameIndex_ = 0;   ///< 前の絵を捨ててからのフレームの数
        bool isOddFrame_ = false;   ///< 2 枚組の絵のうち、どちらへ書くか
        Vector2 previousJitter_{};  ///< 前に使ったずらし
        bool isInitialized_ = false;
    };
}
