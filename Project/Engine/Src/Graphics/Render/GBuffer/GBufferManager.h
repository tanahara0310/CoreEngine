#pragma once

#include <array>
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include <cstdint>
#include <d3d12.h>
#include <wrl.h>

namespace CoreEngine
{
    class DescriptorAllocator;
    class SceneDepth;

    /// @brief G-Buffer管理クラス
    /// @note 遅延ライティングが読む 4 枚の MRT を持つ。ワールド座標は SceneDepth から復元する
    class GBufferManager {
    public:
        /// @brief G-Bufferのターゲットタイプ
        enum class Target : uint32_t {
            AlbedoAO = 0,       ///< PBR: rgb=アルベド,a=AO
            NormalRoughness,    ///< PBR: rgb=ワールド法線(encoded),a=ラフネス（0=アンリット）
            EmissiveMetallic,   ///< PBR: rgb=エミッシブ,a=メタリック
            MotionVector,       ///< rg=NDC空間モーションベクター（現フレーム-前フレーム）, b=印（1=水面。ほかは SurfaceMarks.hlsli）, a=動く物
            Count
        };

        // ターゲット数の定数
        static constexpr uint32_t kTargetCount = static_cast<uint32_t>(Target::Count);

        /// @brief GBuffer レンダーターゲットのフォーマット
        /// @note 実体・RTV・SRV の作成と、GBuffer へ描く PSO の両方がこの表を読む
        static constexpr DXGI_FORMAT kRenderTargetFormats[kTargetCount] = {
                DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,  // AlbedoAO
                DXGI_FORMAT_R16G16B16A16_FLOAT,   // NormalRoughness
                DXGI_FORMAT_R16G16B16A16_FLOAT,   // EmissiveMetallic（エミッシブとアンリット色は 1 を超えてよい）
                DXGI_FORMAT_R16G16B16A16_FLOAT,   // MotionVector
            };

        /// @brief コンピュートシェーダが書き換えるターゲットか（UAV を持つ。デカールが材質を書き換える）
        static constexpr bool HasUav(Target target) { return target != Target::MotionVector; }

        /// @brief 初期化
        /// @param device D3D12デバイス 
        /// @param descriptorAllocator DescriptorManager（RTV/SRVの作成に使用）
        /// @param width 初期幅
        /// @param height 初期高さ
        void Initialize(ID3D12Device* device, DescriptorAllocator* descriptorAllocator, int32_t width, int32_t height);
        /// @brief 画面サイズ変更に合わせて全ターゲットを作り直す
        void Resize(int32_t width, int32_t height);

        /// @brief ジオメトリパスの描画セットアップを行う
        /// @param cmdList コマンドリスト
        /// @param sceneDepth 共有するシーン深度（DSV の供給元）
        void BeginGeometryPass(
            ID3D12GraphicsCommandList* cmdList,
            SceneDepth* sceneDepth);

        /// @brief 全ターゲットと深度を、クリアせずに描画先として束ねる
        /// @param cmdList コマンドリスト
        /// @param sceneDepth 共有するシーン深度（DSV の供給元）
        void BindGeometryTargets(
            ID3D12GraphicsCommandList* cmdList,
            SceneDepth* sceneDepth);

        /// @brief 指定ターゲットのリソース
        ID3D12Resource* GetResource(Target target) const;
        /// @brief 指定ターゲットの RTV ハンドル
        D3D12_CPU_DESCRIPTOR_HANDLE GetRTVHandle(Target target) const;
        /// @brief 指定ターゲットの SRV ハンドル
        D3D12_GPU_DESCRIPTOR_HANDLE GetSRVHandle(Target target) const;
        /// @brief 指定ターゲットの UAV ハンドル（HasUav のターゲットだけ）
        /// @note AlbedoAO の UAV は UNORM なので、書く側で色を sRGB へ直す
        D3D12_GPU_DESCRIPTOR_HANDLE GetUAVHandle(Target target) const;
        /// @brief 指定ターゲットのフォーマット
        DXGI_FORMAT GetFormat(Target target) const;
        /// @brief 全ターゲットのフォーマット配列（PSO の RTV 設定に渡す）
        const DXGI_FORMAT* GetFormats() const;
        /// @brief 指定ターゲットをステート追跡つきで返す（バリア発行はこれを渡す）
        GpuResource& Resource(Target target);

        uint32_t GetTargetCount() const { return kTargetCount; }
        int32_t GetWidth() const { return currentWidth_; }
        int32_t GetHeight() const { return currentHeight_; }
        bool IsInitialized() const { return isInitialized_; }

    private:
        /// @brief G-Buffer の 1 枚分（実体＋現在ステート・RTV/SRV/UAV）
        struct TargetResource {
            GpuResource resource;
            DescriptorHandle rtvHandle{};
            DescriptorHandle srvHandle{};
            DescriptorHandle uavHandle{};
        };

        void CreateOrResizeTarget(Target target);
        void CreateViews(TargetResource& targetResource, Target target, bool createNewDescriptors);
        void ValidateState() const;
        uint32_t ToIndex(Target target) const;

    private:
        std::array<TargetResource, kTargetCount> targets_{};
        ID3D12Device* device_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        bool isInitialized_ = false;
        int32_t currentWidth_ = 0;
        int32_t currentHeight_ = 0;
    };
}
