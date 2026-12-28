#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Graphics/Rain/RainGpuTypes.h"
#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"

#include <array>
#include <cstdint>
#include <d3d12.h>
#include <span>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;

    /// @brief 雨の筋に沿って見下ろした、いちばん上の面の高さの地図
    /// @details カメラのまわり 128m 四方を、8m 四方の区画に分けて持つ。中身はワールドの格子に固定し、
    ///          カメラが動いて入ってきた区画と、動かない物が変わったときの区画だけを作り直す。
    class RainMap
    {
    public:
        /// @brief 地図を作るのに使う値
        struct Input {
            Vector3 cameraPosition{};
            Vector3 rainDirection{ 0.0f, -1.0f, 0.0f }; ///< 雨の落ちる向き（長さ 1）
            D3D12_GPU_DESCRIPTOR_HANDLE scene{};        ///< 加速構造
            uint64_t staticSceneSignature = 0;          ///< 動かない物の並びを表す値（変われば作り直す）
        };

        /// @brief シェーダとバッファを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);

        /// @brief 要る区画を作り直す
        void Update(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 中身を捨てる（次の Update で全部作り直す）
        void Invalidate() { view_.enabled = 0; }

        /// @brief 地図の置き方（まだ無ければ enabled = 0）
        const RainGpu::MapView& GetView() const { return view_; }
        /// @brief 高さの画像
        D3D12_GPU_DESCRIPTOR_HANDLE GetHeights() const { return heightsSrv_.gpuHandle; }
        /// @brief 地面の形の画像（くぼみと、水のとどまりやすさ）
        D3D12_GPU_DESCRIPTOR_HANDLE GetGround() const { return groundSrv_.gpuHandle; }

    private:
        /// @brief 1 辺の区画の数
        static constexpr int32_t kTilesPerSide = 16;

        /// @brief 区画 1 つの状態
        struct Tile {
            int32_t x = 0; ///< ワールドの格子の番号
            int32_t z = 0;
            bool isOutdated = false; ///< 動かない物が変わってから、まだ作り直していない
        };

        /// @brief 区画をまとめて作り直す
        void RebuildTiles(ID3D12GraphicsCommandList* cmdList, const Input& input, std::span<const Tile> tiles);

        GraphicsCore* graphics_ = nullptr;
        ComputePass tracePass_;  ///< 上からレイを撃つ
        ComputePass filterPass_; ///< 幅の狭い物を消す
        ComputePass storePass_;  ///< 地図へ写す
        std::array<GpuStructuredBuffer, 2> work_; ///< 区画の中身を作る間の高さ
        GpuResource heights_;
        DescriptorHandle heightsSrv_{};
        DescriptorHandle heightsUav_{};
        GpuResource ground_;
        DescriptorHandle groundSrv_{};
        DescriptorHandle groundUav_{};

        std::array<Tile, kTilesPerSide * kTilesPerSide> tiles_{};
        RainGpu::MapView view_{};
        uint64_t signature_ = 0;
        size_t refreshCursor_ = 0; ///< 次に作り直しを調べる区画
    };
}
