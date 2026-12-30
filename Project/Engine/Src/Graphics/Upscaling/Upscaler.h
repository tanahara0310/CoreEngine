#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/Upscaling/Dlss/DlssRayReconstruction.h"
#include "Graphics/Upscaling/Dlss/DlssUpscaler.h"
#include "Graphics/Upscaling/Fsr/FsrUpscaler.h"
#include "Graphics/Upscaling/RayReconstructionGuides.h"
#include "Math/MathCore.h"

#include <cstdint>
#include <d3d12.h>
#include <optional>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;
    struct ViewInfo;

    /// @brief 小さく描いた絵を、画面の大きさへ直す計算
    class Upscaler
    {
    public:
        /// @brief 画素ごとの動きを求めるときに渡す物
        struct MotionInput {
            const ViewInfo* view = nullptr;
            const void* scene = nullptr; ///< 今のシーンを見分ける印（変わったら前の絵を捨てる）
            uint64_t frameNumber = 0;
            D3D12_GPU_DESCRIPTOR_HANDLE depth{};        ///< シーンの深度（SRV）
            D3D12_GPU_DESCRIPTOR_HANDLE motionVector{}; ///< G-Buffer の動き（SRV）
            D3D12_GPU_DESCRIPTOR_HANDLE output{};       ///< 書き先（UAV）
            uint32_t width = 0;  ///< シーンを描いた大きさ
            uint32_t height = 0;
            float exposureScale = 1.0f; ///< 今フレームの露出の倍率
        };

        /// @brief 1 回の計算に渡す絵
        struct Input {
            D3D12_GPU_DESCRIPTOR_HANDLE color{};  ///< 小さく描いたシーンの絵（SRV）
            D3D12_GPU_DESCRIPTOR_HANDLE motion{}; ///< WriteMotion が書いた動き（SRV。使わない方式では空）
            D3D12_GPU_DESCRIPTOR_HANDLE depth{};  ///< シーンの深度（SRV。使わない方式では空）
            D3D12_GPU_DESCRIPTOR_HANDLE previousColor{}; ///< 前フレームのシーンの絵（SRV。確かめの表示だけが使う）
            D3D12_GPU_DESCRIPTOR_HANDLE output{}; ///< 画面の大きさの絵（UAV）
            ID3D12Resource* colorResource = nullptr;  ///< color の実物（DLSS へ渡す）
            ID3D12Resource* depthResource = nullptr;  ///< シーンの深度の実物（DLSS へ渡す）
            ID3D12Resource* motionResource = nullptr; ///< motion の実物（DLSS へ渡す）
            ID3D12Resource* outputResource = nullptr; ///< output の実物（DLSS へ渡す）
            uint32_t outputWidth = 0;
            uint32_t outputHeight = 0;
            RayReconstructionGuides::Input guides{}; ///< 手がかりの元の絵（ざらつき取りを DLSS に任せる間だけ使う）
        };

        /// @brief シェーダを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief DLSS を読み込み、この PC で使えるかを返す
        bool PrepareDlss();

        /// @brief DLSS の Ray Reconstruction を読み込み、この PC で使えるかを返す（PrepareDlss の後に呼ぶ）
        bool LoadRayReconstruction();

        /// @brief 今の描く大きさに合わせて Ray Reconstruction を用意する（フレームの命令を積み始める前に呼ぶ）
        /// @return このフレームで使えるなら true
        bool PrepareRayReconstruction();

        /// @brief 使わない方式の作業用の記憶を手放す
        void ReleaseUnused();

        /// @brief このフレームで画素ごとの動きが要るか
        static bool NeedsMotion();

        /// @brief 画素ごとの動きを書き、前のフレームとつながっているかを決める（Execute の前に 1 回だけ呼ぶ）
        void WriteMotion(ID3D12GraphicsCommandList* cmdList, const MotionInput& input);

        /// @brief 絵を画面の大きさへ直す
        void Execute(ID3D12GraphicsCommandList* cmdList, const Input& input);

    private:
        /// @brief 前のフレームとのつながりを見るために控える値
        struct FrameState {
            Matrix4x4 viewMatrix{};
            Matrix4x4 projection{};
            Vector3 position{};
            Vector3 forward{};
            Vector2 jitterNdc{};
            float nearZ = 0.1f;
            float farZ = 1000.0f;
            const void* scene = nullptr;
            uint64_t frameNumber = 0;
        };

        /// @brief DLSS で書く
        /// @return 書けたら true
        bool ExecuteDlss(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 手がかりを書き、DLSS の Ray Reconstruction で書く
        /// @return 書けたら true
        bool ExecuteRayReconstruction(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief FSR で書く
        /// @return 書けたら true
        bool ExecuteFsr(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 今フレームの描く位置のずらし [描く大きさの画素]
        Vector2 GetJitterPixels() const;

        /// @brief 確かめの表示を、このフレームで見せられるか
        static bool CanDrawDebugView(const Input& input);

        /// @brief 確かめの表示を書く
        void DrawDebugView(ID3D12GraphicsCommandList* cmdList, const Input& input);

        GraphicsCore* graphics_ = nullptr;
        ShaderProgramCache* shaderPrograms_ = nullptr;
        ComputePass stretchPass_; ///< 重ねずに引き伸ばすだけの計算
        ComputePass motionPass_;  ///< 画素ごとの動きの計算
        ComputePass debugPass_;   ///< 確かめの表示
        DlssUpscaler dlss_;
        DlssRayReconstruction rayReconstruction_; ///< dlss_ が持つ NGX を使うので、dlss_ より先に壊れる並びに置く
        RayReconstructionGuides guides_;
        FsrUpscaler fsr_;
        GpuResource exposure_; ///< 露出の倍率を書いた 1 画素の絵
        DescriptorHandle exposureSrv_;
        DescriptorHandle exposureUav_;
        uint32_t renderWidth_ = 0; ///< 動きを書いた絵の大きさ
        uint32_t renderHeight_ = 0;
        std::optional<FrameState> previous_; ///< 前に動きを書いたフレーム
        Vector2 jitterDeltaNdc_{};           ///< 今フレームと前フレームの、描く位置のずらしの差
        bool isHistoryLost_ = true;          ///< このフレームで、前の絵を捨てるか
        bool isInitialized_ = false;
    };
}
