#pragma once

#include <d3d12.h>
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include <wrl.h>
#include <cstdint>
#include <string>

namespace CoreEngine
{
    class GraphicsCore;
    class DescriptorAllocator;

    /// @brief DXR パスが使う UAV/SRV 出力テクスチャをスロット単位でまとめて管理するクラス
    /// @details EnsureTexture() はサイズ・フォーマット変更時のみ再確保し、UAV/SRV を作り直す。
    ///          各スロットの現在ステートも保持する。
    /// @note スロットの意味は呼び出し元が決める（平坦な添字なので view 単位でも view×ライト×用途でもよい）。
    class RayTracingOutputViewSet {
    public:
        /// @brief 管理可能なスロット数の上限（RTDenoiser はチャンネル 1 つに 6 スロット使う）
        static constexpr uint32_t kMaxSlotCount = 64;

        /// @brief テクスチャ 1 枚の作成オプション
        struct TextureOptions {
            DXGI_FORMAT format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            /// @brief 奥行きの枚数（2 以上なら 3D の画像）
            UINT depth = 1;
            /// @brief UAV を作るか。false ならリソースに ALLOW_UNORDERED_ACCESS も付けない
            ///        （テンポラル履歴のように「コピー先＋SRV」だけで足りるテクスチャ用）
            bool allowUAV = true;
            /// @brief 作成直後のリソースステート
            D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        };

        /// @brief 指定スロットのテクスチャを確保する（サイズ・フォーマットが同じなら何もしない）
        /// @param slotIndex   スロット番号（0 以上 kMaxSlotCount 未満）
        /// @param ownerName   ログ出力用の呼び出し元名
        /// @param debugName   ディスクリプタのデバッグ名の接頭辞（"_UAV" / "_SRV" が付く）
        /// @return 確保に成功した場合 true
        bool EnsureTexture(
            GraphicsCore* dxCommon,
            DescriptorAllocator* descriptorAllocator,
            UINT width,
            UINT height,
            uint32_t slotIndex,
            const char* ownerName,
            const std::string& debugName,
            const TextureOptions& options);

        D3D12_GPU_DESCRIPTOR_HANDLE GetSRVHandle(uint32_t slotIndex) const { return slots_[slotIndex].srvHandle.gpuHandle; }
        D3D12_GPU_DESCRIPTOR_HANDLE GetUAVHandle(uint32_t slotIndex) const { return slots_[slotIndex].uavHandle.gpuHandle; }
        ID3D12Resource* GetResource(uint32_t slotIndex) const { return slots_[slotIndex].texture.Get(); }
        /// @brief スロットをステート追跡つきで返す（バリア発行はこれを渡す）
        GpuResource& Resource(uint32_t slotIndex) { return slots_[slotIndex].texture; }
        bool HasTexture(uint32_t slotIndex) const { return slots_[slotIndex].texture.IsValid(); }
        UINT GetWidth(uint32_t slotIndex) const { return slots_[slotIndex].width; }
        UINT GetHeight(uint32_t slotIndex) const { return slots_[slotIndex].height; }

        /// @brief サイズが一致しない場合のみ、指定スロットのテクスチャとビューを手放す
        /// @details 実際の再生成は次回の EnsureTexture() 呼び出しまで遅延される。
        void ReleaseIfSizeMismatch(
            GraphicsCore* dxCommon,
            DescriptorAllocator* descriptorAllocator,
            UINT width,
            UINT height,
            uint32_t slotIndex);

    private:
        /// @brief 出力テクスチャ 1 枚分（実体＋現在ステート・UAV/SRV・寸法）
        struct Slot {
            GpuResource texture;
            DescriptorHandle uavHandle{};
            DescriptorHandle srvHandle{};
            UINT width = 0;
            UINT height = 0;
            UINT depth = 1;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        };

        /// @brief スロットのテクスチャと UAV/SRV を、記録中のフレームの GPU 作業が終わってから返す予約をする
        static void RetireSlot(GraphicsCore* dxCommon, DescriptorAllocator* descriptorAllocator, Slot& slot);

        Slot slots_[kMaxSlotCount]{};
    };
}
