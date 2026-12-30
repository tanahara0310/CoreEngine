#pragma once

#include "Math/MathCore.h"

#include <cstdint>
#include <d3d12.h>
#include <filesystem>
#include <memory>

struct NVSDK_NGX_Parameter;

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief NVIDIA の DLSS（小さく描いた絵を何枚も重ねて、画面の大きさに戻す学習済みの計算）を呼ぶ
    /// @details SDK（Externals/DLSS）の無いビルドと、DLSS の使えない PC では、Initialize が false を返す
    class DlssUpscaler
    {
    public:
        /// @brief DLSS の本体の DLL（exe の隣の Binaries に置く）
        static constexpr const wchar_t* kDllName = L"nvngx_dlss.dll";

        /// @brief 1 回の計算に渡す絵（読む絵は NON_PIXEL_SHADER_RESOURCE、書く絵は UNORDERED_ACCESS にしておく）
        struct Input {
            ID3D12Resource* color = nullptr;    ///< 小さく描いたシーンの絵（露出を掛ける前）
            ID3D12Resource* depth = nullptr;    ///< シーンの深度
            ID3D12Resource* motion = nullptr;   ///< 前フレームの位置 - 今の位置（UV の差）
            ID3D12Resource* exposure = nullptr; ///< 露出の倍率を書いた 1 画素の絵
            ID3D12Resource* output = nullptr;   ///< 画面の大きさの絵
            uint32_t renderWidth = 0;
            uint32_t renderHeight = 0;
            uint32_t outputWidth = 0;
            uint32_t outputHeight = 0;
            Vector2 jitterPixels{};     ///< 描く位置のずらし [描く大きさの画素]
            bool isHistoryLost = false; ///< 前の絵を捨てるか
        };

        /// @brief exe の隣の Binaries にある DLSS の DLL の場所（無いとき・SDK の無いビルドでは空）
        static std::filesystem::path FindDll();

        DlssUpscaler();
        ~DlssUpscaler();
        DlssUpscaler(const DlssUpscaler&) = delete;
        DlssUpscaler& operator=(const DlssUpscaler&) = delete;

        /// @brief DLSS を読み込み、この PC で使えるかを確かめる
        /// @return 使えるなら true（使えない理由はログに書く）
        bool Initialize(GraphicsCore* graphics);
        bool IsAvailable() const;

        /// @brief NGX と値をやり取りする入れ物（読み込めていないとき・SDK の無いビルドでは nullptr）
        NVSDK_NGX_Parameter* GetParameters() const;

        /// @brief 絵を画面の大きさへ直す
        /// @details 命令の記録の状態（ルートシグネチャ・PSO・ディスクリプタヒープ）が変わる。ヒープだけは戻す
        /// @return 書けたら true
        bool Execute(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 前の絵などの作業用の記憶を手放す（次に Execute を呼んだときに作り直す）
        void ReleaseFeature();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
}
