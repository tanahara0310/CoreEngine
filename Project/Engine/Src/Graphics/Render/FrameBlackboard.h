#pragma once

#include <d3d12.h>
#include <cstddef>
#include <string>
#include <unordered_map>

#include "Graphics/RHI/Resource/GpuResource.h"

namespace CoreEngine
{
    /// @brief フレーム内で共有する論理リソースの 1 エントリ
    /// @details 実リソースと現在ステートは `GpuResource` が 1 つで持つ
    struct FrameBlackboardResource {
        std::string name;
        D3D12_GPU_DESCRIPTOR_HANDLE srvHandle{};
        GpuResource* resource = nullptr;
        bool isValid = false;

        /// @brief Blackboard エントリをリセットする
        /// @details SRV とリソース参照を無効化し、このフレームで未登録状態へ戻す
        void Reset();
    };

    /// @brief フレーム内共有リソースを論理名で管理するブラックボード
    ///          Pass 間の Read / Write を論理名ベースで整理する。
    class FrameBlackboard {
    public:
        static const char* const SceneColor;
        static const char* const SceneColorSnapshot;
        static const char* const SceneDepth;
        static const char* const SceneDepthCopy; ///< 半透明のシェーダが読む深度の写し（読むフレームだけ）
        static const char* const ReflectionColor;
        static const char* const ReflectionDepth;
        static const char* const SSAO;
        static const char* const RTAO; ///< レイトレーシングの環境光の遮り（RTAO を選んだフレームだけ）
        static const char* const DDGIScreen; ///< 画素ごとの動く光の照り返し（DDGI の点を測ったフレームだけ）
        static const char* const ManyLightsDiffuse;  ///< 点光源・スポット・エリアの拡散（面の色を掛ける前。大量のライトの照明で照らしたフレームだけ）
        static const char* const ManyLightsSpecular; ///< 点光源・スポット・エリアのつや（反射の強さを掛ける前。大量のライトの照明で照らしたフレームだけ）
        static const char* const RTReflection; ///< 物の映り込み（rgb = 面に入ってくる光 / a = 空の映り込みを置き換える割合。撃ったフレームだけ）
        static const char* const ShadowMask;
        static const char* const RTShadowMask; ///< メインライト（0 番）の RT 影のマスク。ほかのライトは RTShadowMaskOf
        static const char* const CloudBuffer;    ///< 半解像度の雲レイマーチ結果（rgb=前乗算輝度, a=透過率）
        static const char* const CloudShadowMap; ///< 太陽方向の雲透過率の上面図
        static const char* const WaterCaustics;
        static const char* const RTWaterCaustics;
        static const char* const RTWaterRefractionColor;
        static const char* const RTWaterReflectionColor;
        static const char* const RTWaterSunVisibility;
        static const char* const RTWaterSeabedHeight;
        static const char* const WaterShoreFoam;
        static const char* const BackBuffer;
        static const char* const PostEffectFinal;
        static const char* const GBufferAlbedoAO;
        static const char* const GBufferNormalRoughness;
        static const char* const GBufferEmissiveMetallic;
        static const char* const GBufferMotionVector;
        static const char* const TAAHistory; ///< 前フレームの TAA 出力（読み取り側）
        static const char* const TAAOutput;  ///< 今フレームの TAA 出力（書き込み側 = 次フレームの履歴）
        static const char* const UpscaleMotion; ///< 超解像に渡す、画素ごとの動き（描く大きさ）
        static const char* const UpscalePreviousColor; ///< 前フレームのシーンの絵（超解像の確かめの表示だけが使う）
        static const char* const UpscaleOutput; ///< 超解像の出力（画面の大きさ）
        static const char* const CASOutput;  ///< CAS（シャープ化）の出力
        static const char* const FFTOceanDisplacement; ///< FFT の海の波面の変位（FFTOceanPass が毎フレーム作る）
        static const char* const SkySpecular;          ///< 空のスペキュラキューブマップ（AtmosphereLUTPass が作り直す）
        static const char* const WaterSeaMap;          ///< 海の範囲マップ（RTWaterSeaMapPass が作り直す）
        static const char* const VolumetricFog;        ///< ボリュメトリックフォグの積み上げた格子（使うフレームだけ）
        static const char* const VolumetricSunDepth;   ///< ボリュメトリックフォグの物の影に使う太陽から見た深さの画像（作ったフレームだけ）

        /// @brief RT 影のマスクの数（影の枠の数。0〜3 は平行光源、4〜7 は局所ライト）
        static constexpr uint32_t kRTShadowMaskCount = 8;

        /// @brief 影の枠の RT 影のマスクの論理名（0 番は RTShadowMask。範囲外は nullptr）
        static const char* RTShadowMaskOf(uint32_t shadowSlot);

        /// @brief PostEffect の中間論理リソース名を生成する
        /// @param index 中間段インデックス
        /// @return PostEffectIntermediateN 形式の論理名
        static std::string MakePostEffectIntermediateName(size_t index);

        /// @brief Blackboard に登録された全論理リソースをクリアする
        void Reset();

        /// @brief 論理名に対応するリソース情報を登録する
        /// @param name 論理リソース名
        /// @param srvHandle リソースを参照する SRV ハンドル
        /// @param resource 実リソース（ステート追跡込み）。SRV だけ登録するなら nullptr
        void SetResource(
            const std::string& name,
            D3D12_GPU_DESCRIPTOR_HANDLE srvHandle,
            GpuResource* resource = nullptr);

        /// @brief 指定した論理リソースを無効化する
        /// @param name 無効化する論理リソース名
        void InvalidateResource(const std::string& name);

        /// @brief 論理名からリソース情報を取得する
        /// @param name 取得対象の論理リソース名
        /// @return 登録済みリソース情報。未登録なら nullptr
        const FrameBlackboardResource* GetResource(const std::string& name) const;

        /// @brief 論理名から SRV ハンドルを取得する
        /// @param name 取得対象の論理リソース名
        /// @param outHandle 取得した SRV ハンドルの出力先
        /// @return 有効な SRV を取得できた場合 true
        bool TryGetSrvHandle(const std::string& name, D3D12_GPU_DESCRIPTOR_HANDLE& outHandle) const;

        /// @brief 論理名が有効なリソースを持つか確認する
        /// @param name 確認対象の論理リソース名
        /// @return 有効なリソースが登録済みなら true
        bool HasResource(const std::string& name) const;

        /// @brief Blackboard 登録情報を RenderGraph リソースへ反映する
        /// @param name 論理リソース名
        /// @param outResource 実リソースの出力先
        /// @return 有効な登録がある場合 true
        bool TryResolveResource(
            const std::string& name,
            GpuResource*& outResource) const;

    private:
        std::unordered_map<std::string, FrameBlackboardResource> resources_;
    };
}
