#pragma once

#include "Graphics/Shader/ShaderBindingContract.h"

#include <cstddef>
#include <iterator>

/// @file
/// @brief パーティクルの描画シェーダーが要求するリソースの契約
/// @details 添字は enum Slot、実体は BaseParticleRenderer が持つ BindingTable（描画中に名前で引かない）。

namespace CoreEngine::ParticleBind
{
    /// @brief Particle.VS/PS.hlsl と ModelParticle.VS/PS.hlsl の契約
    enum Slot : size_t {
        gParticle,
        gTexture,
        gFog,
        gVolumetricFogIntegrated,
        gVolumetricFogFarLight,
        gVolumetricFogFarMedia,
        gLightCounts,
        gDirectionalLights,
        gLocalLights,
        gLightGridList,
        gLightGridCells,
        gLightProfiles,
        gLightShadowVolume,
        gSkyAmbient,
        gSkyIrradianceSH,
        gParticleDraw,
        gSceneDepthTexture,
        gSceneDepthParams,
        gSceneColorTexture,
        Count
    };

    inline constexpr ShaderBindingDecl kDecls[] = {
        { "gParticle", ShaderBindingType::SRV, BindingUsage::Required },
        { "gTexture",  ShaderBindingType::SRV, BindingUsage::Required },
        // FogPass がフォグ定数を供給したフレームだけ差す
        { "gFog",      ShaderBindingType::CBV, BindingUsage::Conditional },
        // フォグの定数が格子を使うビューだけ差す
        { "gVolumetricFogIntegrated", ShaderBindingType::SRV, BindingUsage::Conditional }, // t0, space6
        { "gVolumetricFogFarLight",   ShaderBindingType::SRV, BindingUsage::Conditional }, // t1, space6
        { "gVolumetricFogFarMedia",   ShaderBindingType::CBV, BindingUsage::Conditional }, // b0, space6
        // ライトと影の格子と空の光。モデルの粒と、「光を受ける」板の粒が読む
        { "gLightCounts",       ShaderBindingType::CBV, BindingUsage::Optional },
        { "gDirectionalLights", ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLocalLights",       ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightGridList",     ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightGridCells",    ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightProfiles",     ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightShadowVolume", ShaderBindingType::SRV, BindingUsage::Optional }, // t0, space8
        { "gSkyAmbient",        ShaderBindingType::CBV, BindingUsage::Optional },
        { "gSkyIrradianceSH",   ShaderBindingType::SRV, BindingUsage::Optional },
        // Particle.VS/PS.hlsl だけが持つ。描画ごとの値（連番の絵・柔らかさ）と、柔らかさが読む深度
        { "gParticleDraw",      ShaderBindingType::CBV, BindingUsage::Optional },
        { "gSceneDepthTexture", ShaderBindingType::SRV, BindingUsage::Optional }, // t0, space4
        { "gSceneDepthParams",  ShaderBindingType::CBV, BindingUsage::Optional }, // b0, space4
        // 粒の材質（ParticleSurface.hlsli）だけが持つ。背景の色
        { "gSceneColorTexture", ShaderBindingType::SRV, BindingUsage::Optional }, // t1, space4
    };

    static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");

    /// @brief 粒の材質（`名前.Particle.hlsl`）の契約。材質が色とアルファを両方決めると放出元のテクスチャを読まない
    inline constexpr ShaderBindingDecl kMaterialDecls[] = {
        { "gParticle", ShaderBindingType::SRV, BindingUsage::Required },
        { "gTexture",  ShaderBindingType::SRV, BindingUsage::Optional },
        { "gFog",      ShaderBindingType::CBV, BindingUsage::Conditional },
        { "gVolumetricFogIntegrated", ShaderBindingType::SRV, BindingUsage::Conditional },
        { "gVolumetricFogFarLight",   ShaderBindingType::SRV, BindingUsage::Conditional },
        { "gVolumetricFogFarMedia",   ShaderBindingType::CBV, BindingUsage::Conditional },
        { "gLightCounts",       ShaderBindingType::CBV, BindingUsage::Optional },
        { "gDirectionalLights", ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLocalLights",       ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightGridList",     ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightGridCells",    ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightProfiles",     ShaderBindingType::SRV, BindingUsage::Optional },
        { "gLightShadowVolume", ShaderBindingType::SRV, BindingUsage::Optional },
        { "gSkyAmbient",        ShaderBindingType::CBV, BindingUsage::Optional },
        { "gSkyIrradianceSH",   ShaderBindingType::SRV, BindingUsage::Optional },
        { "gParticleDraw",      ShaderBindingType::CBV, BindingUsage::Optional },
        { "gSceneDepthTexture", ShaderBindingType::SRV, BindingUsage::Optional },
        { "gSceneDepthParams",  ShaderBindingType::CBV, BindingUsage::Optional },
        { "gSceneColorTexture", ShaderBindingType::SRV, BindingUsage::Optional },
    };

    static_assert(std::size(kMaterialDecls) == Slot::Count, "kMaterialDecls と Slot の並びがずれている");
}
