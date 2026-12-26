#include "../Include/Cloth/ClothSimulation.hlsli"

// 重力と風で速度を進め、制約を解く前の位置を求める。固定した粒子は持ち主の動きに沿って置く

// 空気の密度の半分 × 面が受ける抵抗の係数 [kg/m^3]
static const float kClothPressure = 0.6f;
// 布の面に沿って流れる空気に引かれる強さ
static const float kClothFriction = 0.03f;
// 風の速さに対する、乱れの強さ
static const float kClothTurbulence = 0.2f;
// 乱れの模様が繰り返す長さ（8m）の波数 [rad/m]
static const float kClothTurbulenceWave = 6.2831853f / 8.0f;

/// @brief その場所の風の乱れ（風の速さに対する比）
/// @param position ワールドの位置 [m]
/// @param direction 風が吹いていく向き
/// @param travel 模様が風下へ流れた距離 [m]
float3 ClothTurbulence(float3 position, float3 direction, float travel)
{
    const float3 side = normalize(cross(float3(0.0f, 1.0f, 0.0f), direction) + float3(1.0e-6f, 0.0f, 0.0f));
    const float k = kClothTurbulenceWave;
    const float along = dot(position, direction) - travel;
    const float across = dot(position, side);
    const float height = position.y;
    const float push = sin(k * (4.0f * along + 3.0f * height)) + 0.5f * sin(k * (9.0f * along - 5.0f * across));
    const float sway = sin(k * (5.0f * along + 4.0f * height) + 1.3f) + 0.5f * sin(k * (11.0f * along + 6.0f * across) + 2.1f);
    const float lift = sin(k * (6.0f * along + 5.0f * across) + 4.2f);
    return (direction * push + side * sway + float3(0.0f, 0.5f, 0.0f) * lift) * (kClothTurbulence / 1.5f);
}

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint index = dispatchId.x;
    if (index >= gClothPass.count)
    {
        return;
    }

    const ClothParticle particle = gClothParticles[index];
    if (IsClothPinned(particle))
    {
        const float4 rest = float4(particle.restPosition, 1.0f);
        const float3 from = mul(rest, gClothInstances[particle.cloth].previousWorld).xyz;
        const float3 to = mul(rest, gClothInstances[particle.cloth].world).xyz;
        gClothPositions[index] = float4(lerp(from, to, gClothPass.stepEnd), 0.0f);
        return;
    }

    const float dt = gClothPass.stepSeconds;
    const float4 start = gClothStart[index];
    float3 velocity = gClothVelocities[index].xyz;

    float3 wind = gClothInstances[particle.cloth].wind;
    const float windSpeed = length(wind);
    if (windSpeed > 0.01f)
    {
        wind += windSpeed * ClothTurbulence(start.xyz + gClothInstances[particle.cloth].origin, wind / windSpeed,
            gClothInstances[particle.cloth].turbulenceTravel);
    }

    // 面を垂直に押す力と、面に沿って引く力（1kg あたり）
    const float3 relative = wind - velocity;
    const float relativeSpeed = length(relative);
    const float3 normalSum = SumClothNormals(index, particle);
    const float3 normal = normalSum / max(length(normalSum), 1.0e-12f);
    const float facing = dot(relative, normal);
    float3 air = normal * (kClothPressure * facing * abs(facing)) + relative * (kClothFriction * relativeSpeed);
    air *= gClothInstances[particle.cloth].inverseDensity;

    // 1 回で風の速さを追い越さない強さに収める
    const float airLength = length(air);
    const float airLimit = relativeSpeed / dt;
    if (airLength > airLimit)
    {
        air *= airLimit / airLength;
    }

    velocity += (gClothInstances[particle.cloth].gravity + air) * dt;
    velocity *= exp(-gClothInstances[particle.cloth].damping * dt);
    gClothPositions[index] = float4(start.xyz + velocity * dt, start.w);
}
