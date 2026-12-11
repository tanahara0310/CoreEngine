#pragma once

#include "Graphics/Shader/ShaderBindingContract.h"

#include <cstddef>
#include <iterator>

namespace CoreEngine::DeferredLightingBind
{
    /// @brief kDecls の添字。並びを変えるときは kDecls も同時に動かすこと
    enum Slot : size_t {
        gAlbedoAO,
        gNormalRoughness,
        gEmissiveMetallic,
        gSceneDepth,
        gCamera,
        gDeferredView,
        gLightCounts,
        gDirectionalLights,
        gPointLights,
        gSpotLights,
        gAreaLights,
        gRTShadowMask0,
        gRTShadowMask1,
        gRTShadowMask2,
        gRTShadowMask3,
        gRTLocalShadowMask0,
        gRTLocalShadowMask1,
        gRTLocalShadowMask2,
        gRTLocalShadowMask3,
        gRTLocalShadow,
        gSSAO,
        gWaterCaustics,
        gWaterCausticsDebug,
        gSkyAmbient,
        gSkyIrradianceSH,
        gSkySpecularMap,
        gCloudShadowMap,
        gCloudShadow,
        gGBufferMotion,
        gWetSurface,
        gSwashWetness,
        gDDGIVolume,
        gDDGILighting,
        gDDGIIrradiance,
        gDDGIDistance,
        gDDGIProbeData,
        Count
    };

    inline constexpr ShaderBindingDecl kDecls[] = {
        // G-Buffer と深度。これが無いとライティングが成立しないので毎フレーム必須
        { "gAlbedoAO",            ShaderBindingType::SRV, BindingUsage::Required    },
        { "gNormalRoughness",     ShaderBindingType::SRV, BindingUsage::Required    },
        { "gEmissiveMetallic",    ShaderBindingType::SRV, BindingUsage::Required    },
        { "gSceneDepth",          ShaderBindingType::SRV, BindingUsage::Required    },

        // カメラとビューごとの定数（深度復元行列・背景色）
        { "gCamera",              ShaderBindingType::CBV, BindingUsage::Required    },
        { "gDeferredView",        ShaderBindingType::CBV, BindingUsage::Required    },

        // ライト（LightManager が差す。ビュー種別に関わらず毎フレーム）
        { "gLightCounts",         ShaderBindingType::CBV, BindingUsage::Required    },
        { "gDirectionalLights",   ShaderBindingType::SRV, BindingUsage::Required    },
        { "gPointLights",         ShaderBindingType::SRV, BindingUsage::Required    },
        { "gSpotLights",          ShaderBindingType::SRV, BindingUsage::Required    },
        { "gAreaLights",          ShaderBindingType::SRV, BindingUsage::Required    },

        // RT シャドウマスク（無いフレームは 1×1 の白を差す）
        { "gRTShadowMask0",       ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTShadowMask1",       ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTShadowMask2",       ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTShadowMask3",       ShaderBindingType::SRV, BindingUsage::Required    },

        // 局所ライトの RT シャドウマスク（無いフレームは 1×1 の白を差す）と、どの枠がどのライトか
        { "gRTLocalShadowMask0",  ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTLocalShadowMask1",  ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTLocalShadowMask2",  ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTLocalShadowMask3",  ShaderBindingType::SRV, BindingUsage::Required    },
        { "gRTLocalShadow",       ShaderBindingType::CBV, BindingUsage::Required    },

        // SSAO・水中コースティクス（無いフレームは 1×1 の白を差す）
        { "gSSAO",                ShaderBindingType::SRV, BindingUsage::Required    },
        { "gWaterCaustics",       ShaderBindingType::SRV, BindingUsage::Required    },
        { "gWaterCausticsDebug",  ShaderBindingType::CBV, BindingUsage::Required    },

        // 空アンビエント／空スペキュラ（大気の LUT 生成待ちのフレームは差さない）
        { "gSkyAmbient",          ShaderBindingType::CBV, BindingUsage::Conditional },
        { "gSkyIrradianceSH",     ShaderBindingType::SRV, BindingUsage::Conditional },
        { "gSkySpecularMap",      ShaderBindingType::SRV, BindingUsage::Conditional },

        // 雲シャドウ（雲の無いフレームは 1×1 の白と強さ 0 の CB を差す）
        { "gCloudShadowMap",      ShaderBindingType::SRV, BindingUsage::Required    },
        { "gCloudShadow",         ShaderBindingType::CBV, BindingUsage::Required    },

        // 濡れ跡（動く物の印を読む G-Buffer のモーションベクターと、高さごとの濡れ具合の表）。毎フレーム差す
        { "gGBufferMotion",       ShaderBindingType::SRV, BindingUsage::Required    },
        { "gWetSurface",          ShaderBindingType::CBV, BindingUsage::Required    },
        // 浜を上がった膜の濡れ跡（岸の格子が無いフレームは 1×1 の白を差し、gWetSurface.swashEnabled を 0 にする）
        { "gSwashWetness",        ShaderBindingType::SRV, BindingUsage::Required    },

        // 動く光の照り返し（DDGI。使わないフレームは段の数 0 の入れ物と 1×1 の白を差す）
        { "gDDGIVolume",          ShaderBindingType::CBV, BindingUsage::Required    },
        { "gDDGILighting",        ShaderBindingType::CBV, BindingUsage::Required    },
        { "gDDGIIrradiance",      ShaderBindingType::SRV, BindingUsage::Required    },
        { "gDDGIDistance",        ShaderBindingType::SRV, BindingUsage::Required    },
        { "gDDGIProbeData",       ShaderBindingType::SRV, BindingUsage::Required    },
    };

    static_assert(std::size(kDecls) == Slot::Count,
        "kDecls と Slot の並びがずれている");
}
