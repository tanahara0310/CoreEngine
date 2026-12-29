#pragma once

#include "Utility/CVar/CVar.h"

#include <cstdint>
#include <functional>

namespace CoreEngine
{
    /// @brief 小さく描いた絵を、画面の大きさへ直す方式
    enum class UpscaleMethod : int {
        Off = 0,     ///< 使わない（画面の大きさで描く）
        Auto = 1,    ///< DLSS が使えれば DLSS、使えなければ FSR
        DLSS = 2,    ///< NVIDIA の GPU 用
        FSR = 3,     ///< どの GPU でも
        Stretch = 4, ///< 重ねずに引き伸ばすだけ（比べる用）
    };

    /// @brief どれだけ小さく描くか
    enum class UpscaleQuality : int {
        Native = 0,      ///< 等倍
        Quality = 1,     ///< 高画質（1.5 倍に広げる）
        Balanced = 2,    ///< バランス（1.7 倍に広げる）
        Performance = 3, ///< 速さ優先（2 倍に広げる）
    };

    /// @brief 確かめの表示
    enum class UpscaleDebugView : int {
        None = 0,
        Motion = 1,       ///< 物の動き（向きを色、速さを明るさで見せる）
        Reprojection = 2, ///< 前の絵を動きの分だけずらして、今の絵との差を見せる
        SourceColor = 3,  ///< 広げる前の、小さく描いた絵
        // ここから下は、ざらつき取りを DLSS に任せている間だけ見せる
        DiffuseAlbedo = 4,    ///< 渡す手がかり：面の色
        SpecularAlbedo = 5,   ///< 渡す手がかり：映り込みの強さ
        Normal = 6,           ///< 渡す手がかり：法線
        Roughness = 7,        ///< 渡す手がかり：粗さ
        SpecularDistance = 8, ///< 渡す手がかり：映り込みのレイが当たった距離
    };

    /// @brief 超解像の設定（プロジェクトの設定に保存する）
    namespace UpscaleCVars
    {
        extern CVar<int> Method;
        extern CVar<int> Quality;
        extern CVar<float> Sharpness;
        extern CVar<float> MipBias;
        extern CVar<bool> RayReconstruction;
        extern CVar<int> DebugView;
    }

    /// @brief 超解像の、今の設定から決まる値
    namespace Upscaling
    {
        /// @brief 実際に使う方式（自動と、使えない方式の代わりを決めた後の値）
        UpscaleMethod GetActiveMethod();

        /// @brief この PC で使える方式か
        /// @details DLSS は、最初に聞かれたときに読み込んで確かめる
        bool IsAvailable(UpscaleMethod method);

        /// @brief DLSS を読み込んで、使えるかを返す関数を登録する（空なら、使えない扱いになる）
        void SetDlssProbe(std::function<bool()> probe);

        /// @brief 動かしている途中で DLSS が使えなくなったことを知らせる（次のフレームから代わりの方式になる）
        void DisableDlss();

        /// @brief この PC で、影と映り込みのざらつき取りを DLSS（Ray Reconstruction）に任せられるか
        /// @details 最初に聞かれたときに読み込んで確かめる
        bool IsRayReconstructionAvailable();

        /// @brief Ray Reconstruction を読み込んで、使えるかを返す関数を登録する（空なら、使えない扱いになる）
        void SetRayReconstructionProbe(std::function<bool()> probe);

        /// @brief 動かしている途中で Ray Reconstruction が使えなくなったことを知らせる（次のフレームから今のざらつき取りに戻る）
        void DisableRayReconstruction();

        /// @brief 今の設定が Ray Reconstruction を使う組み合わせか（方式が DLSS で動いていて、使う設定になっている）
        bool WantsRayReconstruction();

        /// @brief このフレームで、影と映り込みのざらつき取りを DLSS に任せるか（フレームの途中では変わらない）
        bool IsRayReconstructionActive();

        /// @brief このフレームで任せるかを決める（フレームの命令を積み始める前に 1 回だけ呼ぶ）
        void SetRayReconstructionActive(bool isActive);

        /// @brief 前の絵を重ねる方式を使うか（使う間は TAA を止める）
        bool IsTemporal();

        /// @brief 画面の大きさに対する、描く大きさの割合
        float GetRenderScale();

        /// @brief 描く位置をずらす並びの長さ（大きく広げるほど長い）
        uint32_t GetJitterSampleCount();

        /// @brief 材質の絵を読むときに、ミップの段へ足す値（負 = 細かい絵を読む）
        float GetTextureLodBias();

        /// @brief 計算で作る模様の細かさを決めるとき、描く 1 画素の幅に掛ける値（掛けると画面の 1 画素の幅になる）
        float GetPixelFootprintScale();

        /// @brief 前の絵を捨てる（カメラを別の場所へ移した直後に呼ぶ）
        void ResetHistory();

        /// @brief 前の絵を捨てる頼みが来ていたかを返し、頼みを消す
        bool ConsumeResetRequest();
    }
}
