#pragma once

#include "../BaseRenderer.h"
#include "Graphics/Fog/FogVolumetricResources.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include <d3d12.h>
#include <wrl.h>
#include <memory>

// 前方宣言
namespace CoreEngine {
    class CpuEmitter;
    class Camera;
    class SceneDepth;
    class ShaderReflectionData;
    class ShaderBinder;
    class UploadRing;
    struct ParticleDrawSettings;
}

namespace CoreEngine
{
/// @brief パーティクルレンダラーの基底クラス
/// 共通の処理をまとめ、派生クラスで描画方法のみを実装
class BaseParticleRenderer : public BaseRenderer {
public:
    BaseParticleRenderer() = default;
    ~BaseParticleRenderer() override = default;

    /// @brief 初期化（共通処理）
    /// @param device D3D12デバイス
    void Initialize(ID3D12Device* device) override;

    /// @brief 描画パスの開始（共通処理）
    /// @param cmdList コマンドリスト
    /// @param blendMode ブレンドモード
    void BeginPass(ID3D12GraphicsCommandList* cmdList, BlendMode blendMode = BlendMode::kBlendModeNone) override;

    /// @brief 描画パスの終了（共通処理）
    void EndPass() override;

    /// @brief カメラを設定
    /// @param camera カメラオブジェクト
    void SetCamera(const CoreEngine::Camera* camera) override;

    /// @brief 今フレームのフォグ定数とボリュメトリックの格子を受け取る（gFog・space6）
    /// @details FogPass が毎フレーム供給する。パーティクルは出力がアルファ事前乗算の
    ///          加算合成なので、内散乱を足さない「減衰のみ」バリアントを渡すこと。
    ///          合成なしのパーティクルは全画面の合成の前に描かれるので「何もしない」バリアントを差す。
    void SetFogConstants(D3D12_GPU_VIRTUAL_ADDRESS attenuationOnly,
                         D3D12_GPU_VIRTUAL_ADDRESS disabled,
                         const FogVolumetricResources& volumetric)
    {
        fogCBV_ = attenuationOnly;
        fogDisabledCBV_ = disabled;
        fogVolumetric_ = volumetric;
    }

    /// @brief 描画ごとの値を置く UploadRing と、柔らかい粒が読む深度を受け取る
    void SetFrameServices(UploadRing* uploadRing, SceneDepth* sceneDepth)
    {
        uploadRing_ = uploadRing;
        sceneDepth_ = sceneDepth;
    }

    /// @brief パーティクルを描画（派生クラスで実装）
    /// @param particle CPU の放出元
    /// @note 放出元の Draw から呼ぶ。パスの開始はキューを流す側が済ませている
    virtual void Draw(CoreEngine::CpuEmitter* particle) = 0;

protected:
    /// @brief 今フレームのフォグ定数（0 = 未供給で差さない）
    D3D12_GPU_VIRTUAL_ADDRESS fogCBV_ = 0;
    D3D12_GPU_VIRTUAL_ADDRESS fogDisabledCBV_ = 0;
    FogVolumetricResources fogVolumetric_{};

    /// @brief BeginPass で受け取ったブレンドモード
    BlendMode currentBlendMode_ = BlendMode::kBlendModeNone;

    /// @brief 描画ごとの値を置く所と、柔らかい粒が読む深度
    UploadRing* uploadRing_ = nullptr;
    SceneDepth* sceneDepth_ = nullptr;

    /// @brief フォグ定数とボリュメトリックの格子を差す（BeginPass の後に呼ぶ）
    void BindFogResources(ShaderBinder& binder);

    /// @brief ルートシグネチャから引いたシェーダーの結線（添字は ParticleBind::Slot）
    BindingTable bindings_;

    // ──────────────────────────────────────────────────────────
    // 共通リソース
    // ──────────────────────────────────────────────────────────
    
    ID3D12Device* device_ = nullptr;
    ID3D12GraphicsCommandList* cmdList_ = nullptr;
    const CoreEngine::Camera* camera_ = nullptr;

    // BaseRenderer から継承したサブシステムを使用（pipelineMg_, rootSignatureMg_, shaderCompiler_, reflectionBuilder_ は削除）

    // ──────────────────────────────────────────────────────────
    // 共通処理メソッド
    // ──────────────────────────────────────────────────────────

    /// @brief ルートシグネチャの作成（共通実装）
    void CreateRootSignature();

    /// @brief 基本的な検証を行う
    /// @param particle CPU の放出元
    /// @return 描画可能な場合true
    bool ValidateDrawCall(CoreEngine::CpuEmitter* particle) const;

    /// @brief 共通のリソース設定を行う
    /// @param particle CPU の放出元
    /// @param textureHandle テクスチャハンドル
    void SetupCommonResources(CoreEngine::CpuEmitter* particle, D3D12_GPU_DESCRIPTOR_HANDLE textureHandle);

    /// @brief インスタンシングとテクスチャとフォグと描画ごとの値を差す（描画の直前に呼ぶ）
    /// @param instancingSrv インスタンシングバッファの SRV
    /// @param textureHandle テクスチャハンドル
    /// @param drawSettings 放出元の描き方（連番の絵・柔らかさ）
    void BindDrawResources(D3D12_GPU_DESCRIPTOR_HANDLE instancingSrv, D3D12_GPU_DESCRIPTOR_HANDLE textureHandle,
        const ParticleDrawSettings& drawSettings);

    // ──────────────────────────────────────────────────────────
    // 派生クラスで実装すべき純粋仮想関数
    // ──────────────────────────────────────────────────────────

    /// @brief パイプラインステートオブジェクトの作成（派生クラスで実装）
    virtual void CreatePSO() = 0;

    /// @brief BeginPassでの追加処理（派生クラスでオーバーライド可能）
    virtual void OnBeginPass() {}

    // ──────────────────────────────────────────────────────────
    // ルートシグネチャの元になるシェーダー
    // ──────────────────────────────────────────────────────────

    /// @brief ルートシグネチャ構築に使う頂点シェーダーのパス
    /// @details CreateRootSignature がこれをコンパイルしてリフレクションを取る。
    ///          自前のシェーダーを持つ派生クラスはここを差し替えることで、
    ///          そのシェーダーが宣言したリソースだけを含む RS が組まれる。
    virtual const wchar_t* GetVertexShaderPath() const {
        return L"Engine/Assets/Shaders/Particle/Particle.VS.hlsl";
    }

    /// @brief ルートシグネチャ構築に使うピクセルシェーダーのパス
    virtual const wchar_t* GetPixelShaderPath() const {
        return L"Engine/Assets/Shaders/Particle/Particle.PS.hlsl";
    }
};
}
