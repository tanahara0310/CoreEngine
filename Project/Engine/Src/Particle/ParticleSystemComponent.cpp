#include "pch.h"
#include "Particle/ParticleSystemComponent.h"

#include "GameObject/Component/Core/ComponentFactory.h"
#include "Particle/ParticleBillboardNames.h"

REFLECT_DEFINE_BEGIN(CoreEngine::ParticleSystemComponent, "パーティクル")
    REFLECT_PARTIAL()
    REFLECT_JSON(SaveModulesToJson, LoadModulesFromJson)
    REFLECT_ACCESSOR("texture", "テクスチャ", GetTextureAsset, SetTextureAsset,
        p.assetType = ::CoreEngine::AssetType::Texture, p.emptyText = &DescribeDefaultTexture)
    REFLECT_ACCESSOR("model", "モデル", GetModelAsset, SetModelAsset,
        p.assetType = ::CoreEngine::AssetType::Model,
        p.tooltip = "指すと、板ポリの代わりにこのモデルを粒として描く")
    REFLECT_ENUM_ACCESSOR("blendMode", "ブレンド", GetBlendMode, SetBlendMode, ::CoreEngine::kBlendModeNames,
        p.tooltip = "背景との合成のしかた。炎や光は「加算」、煙は「アルファ」が向く")
    REFLECT_ENUM_ACCESSOR("billboard", "ビルボード", GetBillboardType, SetBillboardType, ::CoreEngine::kParticleBillboardNames,
        p.tooltip = "板ポリの向き。草や炎の柱のように立てたいものは「Y 軸だけ回す」。モデルの粒では使わない")
    REFLECT_ACCESSOR("rayTracing", "レイトレーシング", IsRayTracingEnabled, SetRayTracingEnabled,
        p.tooltip = "モデルの粒だけ。オフにすると、影・映り込み・水面の反射と屈折・照り返しのどれにも出ない")
    REFLECT_ENUM_ACCESSOR("castShadows", "影を落とす", GetCastShadows, SetCastShadows, ::CoreEngine::kRTCastShadowNames,
        p.tooltip = "モデルの粒だけ。自動は、ブレンドがなしなら落とし、それ以外なら落とさない")
    REFLECT_ENUM_ACCESSOR("visibleInReflections", "反射・屈折に映る", GetVisibleInReflections, SetVisibleInReflections,
        ::CoreEngine::kRTReflectedNames,
        p.tooltip = "モデルの粒だけ。映り込み・水面の反射と屈折・照り返しに出るか。自動は、ブレンドがなしなら出て、それ以外なら出ない")
    REFLECT_METHOD("Play", "再生", Play)
    REFLECT_METHOD("Stop", "停止", Stop)
    REFLECT_METHOD("IsPlaying", "再生中か", IsPlaying)
    REFLECT_METHOD("Clear", "粒を消す", Clear)
    REFLECT_METHOD("Emit", "放出", Emit, m.tooltip = "指定した数の粒をすぐに出す")
REFLECT_DEFINE_END()
REFLECT_REGISTER(CoreEngine::ParticleSystemComponent)
COMPONENT_REGISTER(CoreEngine::ParticleSystemComponent)

namespace CoreEngine
{
    ParticleSystemComponent::ParticleSystemComponent()
        : ParticleSystemComponentBase(std::make_unique<CpuEmitter>())
    {
    }

    ParticleSystemComponent::~ParticleSystemComponent() = default;

    void ParticleSystemComponent::Emit(uint32_t count)
    {
        // 呼んだ時点のオブジェクトの位置から出す
        emitter_->SetWorldMatrix(MathCore::Matrix::Translation(GetEmitterPosition()));
        emitter_->Emit(count);
    }
}
