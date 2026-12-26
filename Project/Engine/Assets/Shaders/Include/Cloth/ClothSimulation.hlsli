#ifndef CLOTH_SIMULATION_HLSLI
#define CLOTH_SIMULATION_HLSLI

// 布の計算の段が共有する型と入れ物。C++ 側は Graphics/Cloth/ClothGpuTypes.h と一致させること
// 計算の座標は、ワールドと同じ向きと大きさで、原点を持ち主の位置に置く

static const uint kClothGroupSize = 64;
static const uint kClothNoParticle = 0xffffffffu;

static const uint kClothParticlePinned = 1u << 0;

static const uint kClothInstanceReset = 1u << 0;
static const uint kClothInstanceClearVelocity = 1u << 1;
static const uint kClothInstanceSkinned = 1u << 2; // 骨で動くモデルの布
static const uint kClothInstanceLimited = 1u << 3; // 付いていく先から離れてよい距離に限りがある

static const uint kClothPassStill = 1u << 0;   // 動いていない頂点を書く
static const uint kClothPassSkinned = 1u << 1; // 骨で動くモデルの布の、付いていく先を求める

static const uint kClothConstraintKindBits = 2;
static const uint kClothConstraintBend = 2;

// グループに入らない制約の直しを、整数で足し合わせるときの 1m あたりの値
static const float kClothOverflowScale = 1048576.0f;

struct ClothParticle
{
    float3 restPosition; // 最初の形の位置（モデルのローカル座標）
    float area;          // 受け持つ面積 [m^2]
    uint cloth;
    uint flags;
    uint triangleBegin;
    uint triangleCount;
    uint tetherAnchor;   // 離れてよい距離を測る相手の固定粒子
    float tetherLength;  // 相手までの布の上の距離 [m]
    uint frameNeighbor;  // 接線の向きを決めるとなりの粒子
    float distanceRatio; // 動ける距離（ClothInstance::maxDistance に対する比）
    uint modelVertex;    // 付いていく先を取るモデルの頂点（骨で動くモデル）
};

/// 粒子が付いていく先（骨か持ち主の動きだけで決まる位置。計算の座標）
struct ClothTarget
{
    float3 from; // フレームの始めの位置
    float3 to;   // フレームの終わりの位置
    float3 normal; // 面の表の向き（骨で動くモデルだけ。ほかは 0）
};

struct ClothConstraint
{
    uint a;
    uint b;
    float restLength;
    uint clothAndKind; // 布の番号 << kClothConstraintKindBits | 種類
};

struct ClothVertex
{
    uint particle;  // kClothNoParticle なら、元の頂点のまま動かない
    float3 normal;  // 粒子の枠の (接線, 従法線, 法線) の成分
    float3 tangent;
    uint modelVertex; // モデルの頂点の番号
};

struct ClothInstance
{
    float4x4 world;         // モデルのローカル -> 計算の座標
    float4x4 toLocal;       // 計算の座標 -> モデルのローカル
    float4x4 previousToLocal; // 前に計算したときの計算の座標 -> モデルのローカル
    float4x4 carry;         // 前に計算したときの計算の座標 -> 今の計算の座標
    float3 gravity;
    float damping;
    float3 wind;
    float inverseDensity;
    float3 compliance;      // 制約の種類ごとの柔らかさ（曲がりは、制約の長さが 0.1m のときの値）
    float tetherScale;
    float3 origin;          // 計算の座標の原点（ワールド）
    float turbulenceTravel; // 風の乱れの模様が風下へ流れた距離 [m]
    uint flags;
    uint colliderBegin;     // 当たる球・カプセル・箱の始まりと数
    uint colliderCount;
    uint collisionTriangleBegin; // 当たる三角形の始まりと数
    uint collisionTriangleCount;
    float thickness;        // 当たる物の表面から浮かせる距離 [m]
    float friction;
    float maxDistance;      // 付いていく先から離れてよい距離の上限 [m]
    float insideDistance;   // 付いていく先の面より裏へ入ってよい距離 [m]
    uint3 padding;
};

struct ClothPassConstants
{
    uint begin;
    uint count;
    float stepSeconds;
    float stepEnd; // この回の終わりの、フレームの中での位置（0〜1）
    uint cloth;
    uint flags;
    float frameSeconds; // フレームで進める時間の合計 [s]
    uint padding;
};

// VertexData（64 バイト）。構造化バッファの詰め方を C++ と合わせるため、スカラーで並べる
struct ClothMeshVertex
{
    float posX, posY, posZ, posW;
    float u, v;
    float nX, nY, nZ;
    float tX, tY, tZ;
    float a0, a1, a2, a3;
};

ConstantBuffer<ClothPassConstants> gClothPass : register(b0);

StructuredBuffer<ClothParticle> gClothParticles : register(t0);
StructuredBuffer<uint2> gClothTriangles : register(t1); // 粒子のまわりの三角形の、残り 2 つの粒子
StructuredBuffer<ClothConstraint> gClothConstraints : register(t2);
StructuredBuffer<ClothInstance> gClothInstances : register(t3);
StructuredBuffer<ClothVertex> gClothVertices : register(t4);
StructuredBuffer<ClothMeshVertex> gClothSourceVertices : register(t5); // モデルの元の頂点

RWStructuredBuffer<float4> gClothStart : register(u0);     // この回の始めの位置（w は重さの逆数。固定は 0）
RWStructuredBuffer<float4> gClothPositions : register(u1); // この回で解いている位置
RWStructuredBuffer<float4> gClothVelocities : register(u2);
RWStructuredBuffer<int4> gClothOverflow : register(u3);    // グループに入らない制約の直しの合計（w は足した数）
RWStructuredBuffer<uint> gClothCounters : register(u4);    // 布ごとの、最初の形へ戻した粒子の数の合計
RWStructuredBuffer<ClothMeshVertex> gClothOutputVertices : register(u5);
RWStructuredBuffer<float4> gClothPreviousPositions : register(u6);
RWStructuredBuffer<ClothTarget> gClothTargets : register(u9);
RWStructuredBuffer<float4> gClothPreviousLocals : register(u10); // 1 フレーム前の粒子の位置（モデルのローカル座標）

bool IsClothPinned(ClothParticle particle)
{
    return (particle.flags & kClothParticlePinned) != 0;
}

/// @brief この回の終わりの、粒子が付いていく先の位置
float3 GetClothTargetPosition(ClothTarget target)
{
    return lerp(target.from, target.to, gClothPass.stepEnd);
}

/// @brief 粒子のまわりの三角形の法線の合計（gClothStart の形から求める。長さは面積の 2 倍の合計）
float3 SumClothNormals(uint index, ClothParticle particle)
{
    const float3 center = gClothStart[index].xyz;
    float3 sum = 0.0f;
    for (uint i = 0; i < particle.triangleCount; ++i)
    {
        const uint2 others = gClothTriangles[particle.triangleBegin + i];
        sum += cross(gClothStart[others.x].xyz - center, gClothStart[others.y].xyz - center);
    }
    return sum;
}

#endif // CLOTH_SIMULATION_HLSLI
