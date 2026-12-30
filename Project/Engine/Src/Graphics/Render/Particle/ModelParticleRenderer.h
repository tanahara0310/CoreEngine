#pragma once

#include "BaseParticleRenderer.h"
#include "Graphics/RootSignature/RootSlot.h"
#include <d3d12.h>
#include <wrl.h>

namespace CoreEngine
{
/// @brief モデルパーティクル専用レンダラー
/// @details 板ポリパーティクルと違い形状由来の法線を持つので、シーンのライトで
///          陰影を付けて立体感を出す。そのために板ポリとは別のピクセルシェーダーを使う。
class ModelParticleRenderer : public BaseParticleRenderer {
public:
    ModelParticleRenderer() = default;
    ~ModelParticleRenderer() override = default;

    /// @brief このレンダラーがサポートする描画タイプを取得
    /// @return 描画パスタイプ
    RenderPassType GetRenderPassType() const override { return RenderPassType::ModelParticle; }

    /// @brief モデルの粒を描画
    /// @param particle CPU の放出元
    void Draw(CpuEmitter* particle) override;

protected:
    /// @brief パイプラインステートオブジェクトの作成（モデル用）
    void CreatePSO() override;

    /// @brief パス開始時にライトを差す
    void OnBeginPass() override;

    const wchar_t* GetVertexShaderPath() const override {
        return L"Engine/Assets/Shaders/Particle/ModelParticle.VS.hlsl";
    }

    /// @note 板ポリ用の Particle.PS.hlsl と違い、こちらはライティングを行う
    const wchar_t* GetPixelShaderPath() const override {
        return L"Engine/Assets/Shaders/Particle/ModelParticle.PS.hlsl";
    }
};
}
