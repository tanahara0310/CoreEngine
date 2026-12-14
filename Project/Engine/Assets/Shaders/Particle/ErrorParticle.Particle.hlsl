// 粒の材質を描けないとき（シェーダの誤り）の色
#include "ParticleSurface.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    OUT.color = float3(1.0f, 0.0f, 1.0f);
}
