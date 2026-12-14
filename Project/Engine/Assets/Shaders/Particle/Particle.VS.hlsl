#include "Particle.hlsli"

StructuredBuffer<ParticleForGPU> gParticle : register(t0);
ConstantBuffer<ParticleDrawParams> gParticleDraw : register(b1);

struct VertexShaderInput
{
    float32_t4 position : POSITION0;
    float32_t2 texcoord : TEXCOORD0;
    float32_t3 normal : NORMAL0;
};

VertexShaderOutput main(VertexShaderInput input, uint32_t instanceId : SV_InstanceID)
{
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
    return output;
}
