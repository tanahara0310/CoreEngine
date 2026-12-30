#include "Particle.hlsli"
    
StructuredBuffer<ParticleForGPU> gParticle : register(t0);

struct VertexShaderInput
{
    float32_t4 position : POSITION0;
    float32_t2 texcoord : TEXCOORD0;
    float32_t3 normal : NORMAL0;
};

VertexShaderOutput main(VertexShaderInput input, uint32_t instanceId : SV_InstanceID)
{
    VertexShaderOutput output;
    
    // モデルの頂点座標をそのまま使用（ビルボード変換なし）
    output.texcoord = input.texcoord;
    output.nextTexcoord = input.texcoord;
    output.frameBlend = 0.0f;
    output.position = mul(input.position, gParticle[instanceId].WVP);
    output.normal = normalize(mul(input.normal, (float32_t3x3) gParticle[instanceId].World));
    output.color = gParticle[instanceId].Color;
    output.worldPosition = mul(input.position, gParticle[instanceId].World).xyz;
    output.quadTexcoord = input.texcoord;
    output.life = gParticle[instanceId].Life;
    output.custom = gParticle[instanceId].Custom.xy;
    output.light = float32_t3(1.0f, 1.0f, 1.0f); // モデルの粒は、ピクセルシェーダが法線で照らす
    
    return output;
}
