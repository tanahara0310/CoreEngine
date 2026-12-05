#pragma once

#include <d3d12.h>
#include <string>

namespace CoreEngine
{
    class CustomShaderPipeline;

    /// @brief アプリ側からカスタムシェーダーのパスを提供するインターフェース
    class ICustomShaderProvider {
    public:
        virtual ~ICustomShaderProvider() = default;

        /// @brief カスタム頂点シェーダーのファイル名を返す（空文字列 = 既定シェーダーを使用）
        /// @note ファイル名のみ指定。ディレクトリは AssetDatabase が自動解決する。
        virtual std::wstring GetVertexShaderPath() const { return {}; }

        /// @brief カスタムピクセルシェーダーのファイル名を返す（空文字列 = 既定シェーダーを使用）
        /// @note ファイル名のみ指定。ディレクトリは AssetDatabase が自動解決する。
        virtual std::wstring GetPixelShaderPath() const { return {}; }

        /// @brief コンピュートシェーダーのファイル名を返す（空文字列 = 使用しない）
        /// @note CS は描画パイプラインとは独立。OnUpdate() 内で Dispatch すること。
        /// @note ファイル名のみ指定。ディレクトリは AssetDatabase が自動解決する。
        virtual std::wstring GetComputeShaderPath() const { return {}; }

        /// @brief フォワード描画用 PSO のカリングモードを返す
        /// @note 既定は背面カリング。必要なオブジェクトのみオーバーライドする。
        virtual D3D12_CULL_MODE GetCullMode() const { return D3D12_CULL_MODE_BACK; }

        /// @brief フォワード描画用 PSO の深度書き込み（DepthWriteMask）を有効にするか返す
        /// @note 既定は有効（DepthWriteMask::ALL）。半透明エフェクト等で深度を汚したくない
        ///       オブジェクトは false（DepthWriteMask::ZERO 相当）をオーバーライドする。
        virtual bool GetDepthWriteEnable() const { return true; }

        /// @brief ブレンドするモードで描くときも深度を書くか返す
        /// @note 既定は書かない（半透明は深度を書かない）。水面のように、アルファ 1 で出して
        ///       背景を自分で合成する物だけ true をオーバーライドする。
        virtual bool WritesDepthWhenBlending() const { return false; }

        /// @brief フォワード描画時に SV_TARGET1 へモーションベクターを書くか返す
        /// @details true なら PSO が MRT 2 枚で構築される（描画パス側も同じ 2 枚を OMSetRenderTargets すること）。
        /// @note 水面のようにフォワードで描く不透明相当は、書かないとカメラ移動中に TAA でぼける。
        virtual bool WritesMotionVector() const { return false; }

        /// @brief カスタムルートパラメータをバインドする（エンジン既定バインド完了後に呼ばれる）
        /// @param cmdList 現在のコマンドリスト
        /// @param pipeline 構築済みカスタムパイプライン（GetForwardReflection() のリフレクションから BindingTable を引ける）
        /// @note 追加の CBV/SRV を独自 RootSignature のスロットへバインドしたい場合にオーバーライドする。
        virtual void BindCustomResources(
            [[maybe_unused]] ID3D12GraphicsCommandList* cmdList,
            [[maybe_unused]] const CustomShaderPipeline* pipeline) const {}
    };

} // namespace CoreEngine
