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

    /// @brief NVIDIA の DLSS Ray Reconstruction（ざらついた絵のざらつき取りと、画面の大きさへ広げる計算を 1 回で行う）を呼ぶ
    /// @details DLSS（DlssUpscaler）が動いている PC だけで使える。SDK の無いビルドでは Initialize が false を返す
    class DlssRayReconstruction
    {
    public:
        /// @brief Ray Reconstruction の本体の DLL（DLSS の DLL の隣に置く）
        static constexpr const wchar_t* kDllName = L"nvngx_dlssd.dll";

        /// @brief 描く大きさと、広げた後の大きさ
        struct Size {
            uint32_t renderWidth = 0;
            uint32_t renderHeight = 0;
            uint32_t outputWidth = 0;
            uint32_t outputHeight = 0;
            bool operator==(const Size&) const = default;
        };

        /// @brief 1 回の計算に渡す絵（読む絵は NON_PIXEL_SHADER_RESOURCE、書く絵は UNORDERED_ACCESS にしておく）
        struct Input {
            ID3D12Resource* color = nullptr;  ///< 小さく描いた、ざらついたままのシーンの絵（露出を掛ける前）
            ID3D12Resource* depth = nullptr;  ///< シーンの深度
            ID3D12Resource* motion = nullptr; ///< 前フレームの位置 - 今の位置（UV の差）
            ID3D12Resource* diffuseAlbedo = nullptr;   ///< 面の色（金属の分を引いた値）
            ID3D12Resource* specularAlbedo = nullptr;  ///< 映り込みの強さ
            ID3D12Resource* normalRoughness = nullptr; ///< rgb = ワールド空間の法線・a = 粗さ
            ID3D12Resource* specularDistance = nullptr; ///< 映り込みのレイが当たった距離 [m]
            ID3D12Resource* output = nullptr; ///< 画面の大きさの絵
            Matrix4x4 worldToView{};          ///< ビュー行列
            Matrix4x4 viewToClip{};           ///< 射影行列（描く位置のずらしを除いた値）
            Vector2 jitterPixels{};           ///< 描く位置のずらし [描く大きさの画素]
            bool isHistoryLost = false;       ///< 前の絵を捨てるか
        };

        /// @brief DLSS の DLL の隣にある、Ray Reconstruction の DLL の場所（無いとき・SDK の無いビルドでは空）
        static std::filesystem::path FindDll();

        DlssRayReconstruction();
        ~DlssRayReconstruction();
        DlssRayReconstruction(const DlssRayReconstruction&) = delete;
        DlssRayReconstruction& operator=(const DlssRayReconstruction&) = delete;

        /// @brief この PC で使えるかを確かめる
        /// @param parameters DLSS を読み込んだときの NGX の値（DlssUpscaler::GetParameters）
        /// @return 使えるなら true（使えない理由はログに書く）
        bool Initialize(GraphicsCore* graphics, NVSDK_NGX_Parameter* parameters);
        bool IsAvailable() const;

        /// @brief 絵の大きさに合わせて用意する（用意できているなら何もしない）
        /// @details フレームの命令を積み始める前に呼ぶ
        /// @return Execute を呼べるなら true
        bool Prepare(const Size& size);

        /// @brief ざらつきを取りながら、絵を画面の大きさへ直す
        /// @details 命令の記録の状態（ルートシグネチャ・PSO・ディスクリプタヒープ）が変わる。ヒープだけは戻す
        /// @return 書けたら true
        bool Execute(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 前の絵などの作業用の記憶を手放す
        void Release();

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
}
