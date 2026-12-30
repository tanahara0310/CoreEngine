#include "Particle.hlsli"
#include "ParticleLighting.hlsli"

StructuredBuffer<ParticleForGPU> gParticle : register(t0);
ConstantBuffer<ParticleDrawParams> gParticleDraw : register(b1);

struct VertexShaderInput
{
    float32_t4 position : POSITION0;
    float32_t2 texcoord : TEXCOORD0;
    float32_t3 normal : NORMAL0;
};

/// @brief 板の角より中心に寄せて光を求める割合（角は壁や床の中に入りやすい）
static const float32_t kLightPointInset = 0.5f;

/// @brief 粒の色に掛ける、届いた光の明るさ
float32_t3 ParticleLight(float32_t3 worldPosition)
{
    return gParticleDraw.receiveLight != 0u ? CalculateParticleLight(worldPosition) : float32_t3(1.0f, 1.0f, 1.0f);
}

/// @brief リボンの区間 instanceId の頂点（板の U で区間の両端の点、V で帯の縁を選ぶ）
VertexShaderOutput RibbonVertex(VertexShaderInput input, uint32_t instanceId)
{
    const bool backFacing = gParticle[instanceId].World[0].w > 0.5f;
    const bool nextPoint = (input.texcoord.x > 0.5f) != backFacing;
    const ParticleForGPU ribbonPoint = gParticle[instanceId + (nextPoint ? 1u : 0u)];
    const float32_t3 world = lerp(ribbonPoint.World[0].xyz, ribbonPoint.World[1].xyz, input.texcoord.y);
    const float32_t2 uv = float32_t2(ribbonPoint.World[2].w, input.texcoord.y);

    VertexShaderOutput output;
    output.position = mul(float32_t4(world, 1.0f), ribbonPoint.WVP);
    output.texcoord = uv;
    output.nextTexcoord = uv;
    output.frameBlend = 0.0f;
    output.normal = ribbonPoint.World[2].xyz;
    output.color = ribbonPoint.Color;
    output.worldPosition = world;
    output.quadTexcoord = uv;
    output.life = ribbonPoint.Life;
    output.custom = ribbonPoint.Custom.xy;
    output.light = ParticleLight(world);
    return output;
}

VertexShaderOutput main(VertexShaderInput input, uint32_t instanceId : SV_InstanceID)
{
    if (gParticleDraw.ribbon != 0u)
    {
        return RibbonVertex(input, instanceId);
    }

    const ParticleForGPU particle = gParticle[instanceId];

    VertexShaderOutput output;
    ApplyFlipbook(gParticleDraw, particle.Life, input.texcoord, output.texcoord, output.nextTexcoord, output.frameBlend);
    output.position = mul(input.position, particle.WVP);
    output.normal = normalize(mul(input.normal, (float32_t3x3) particle.World));
    output.color = particle.Color;
    output.worldPosition = mul(input.position, particle.World).xyz;
    output.quadTexcoord = input.texcoord;
    output.life = particle.Life;
    output.custom = particle.Custom.xy;
    output.light = ParticleLight(lerp(output.worldPosition, particle.World[3].xyz, kLightPointInset));
    return output;
}
