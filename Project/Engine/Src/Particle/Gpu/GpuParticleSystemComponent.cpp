#include "pch.h"
#include "Particle/Gpu/GpuParticleSystemComponent.h"

#include "GameObject/Component/Core/ComponentFactory.h"
#include "Particle/ParticleBillboardNames.h"

REFLECT_DEFINE_BEGIN(CoreEngine::GpuParticleSystemComponent, "GPU パーティクル")
    REFLECT_PARTIAL()
    REFLECT_JSON(SaveModulesToJson, LoadModulesFromJson)
    REFLECT_ACCESSOR("texture", "テクスチャ", GetTextureAsset, SetTextureAsset,
        p.assetType = ::CoreEngine::AssetType::Texture, p.emptyText = &DescribeDefaultTexture)
    REFLECT_ENUM_ACCESSOR("blendMode", "ブレンド", GetBlendMode, SetBlendMode, ::CoreEngine::kBlendModeNames,
        p.tooltip = "背景との合成のしかた。炎や光は「加算」、煙は「アルファ」が向く")
    REFLECT_ENUM_ACCESSOR("billboard", "ビルボード", GetBillboardType, SetBillboardType, ::CoreEngine::kParticleBillboardNames,
        p.tooltip = "板ポリの向き。草や炎の柱のように立てたいものは「Y 軸だけ回す」")
    REFLECT_METHOD("Play", "再生", Play)
    REFLECT_METHOD("Stop", "停止", Stop)
    REFLECT_METHOD("IsPlaying", "再生中か", IsPlaying)
REFLECT_DEFINE_END()
REFLECT_REGISTER(CoreEngine::GpuParticleSystemComponent)
COMPONENT_REGISTER(CoreEngine::GpuParticleSystemComponent)

namespace CoreEngine
{
    GpuParticleSystemComponent::GpuParticleSystemComponent()
        : ParticleSystemComponentBase(std::make_unique<GpuEmitter>())
    {
    }

    GpuParticleSystemComponent::~GpuParticleSystemComponent() = default;
}
