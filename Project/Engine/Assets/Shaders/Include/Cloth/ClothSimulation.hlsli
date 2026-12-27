#ifndef CLOTH_SIMULATION_HLSLI
#define CLOTH_SIMULATION_HLSLI

// 布の計算の段が共有する型と入れ物。C++ 側は Graphics/Cloth/ClothGpuTypes.h と一致させること
// 計算の座標は、ワールドと同じ向きと大きさで、原点を持ち主の位置に置く

static const uint kClothGroupSize = 64;
static const uint kClothNoParticle = 0xffffffffu;
static const uint kClothNoElement = 0xffffffffu;

static const uint kClothParticlePinned = 1u << 0;

static const uint kClothInstanceReset = 1u << 0;
static const uint kClothInstanceClearVelocity = 1u << 1;
static const uint kClothInstanceSkinned = 1u << 2; // 骨で動くモデルの布
static const uint kClothInstanceLimited = 1u << 3; // 付いていく先から離れてよい距離に限りがある
static const uint kClothInstanceResume = 1u << 4;  // 休んでいた布を、付いていく先からのずれを保ったまま今の姿勢へ移す
static const uint kClothInstanceSeparate = 1u << 5; // ほかの布と自分の折り重なりから離れる

static const uint kClothPassStill = 1u << 0;   // 動いていない頂点を書く
static const uint kClothPassSkinned = 1u << 1; // 骨で動くモデルの布（付いていく先か、頂点の骨だけの位置を、骨で変形した頂点から取る）
static const uint kClothPassForgetSides = 1u << 2; // ほかの布のどちら側に居たかの記憶が無い

static const uint kClothBlockHalfRate = 1u << 31; // ブロックの数に付ける印：半分の回数で進める布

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
    uint sheet;          // 三角形でつながった、ひとつながりの布の番号
    float radius;        // ほかの布が触れる、粒子のまわりの円い面の半径 [m]
    uint restNormal;     // 最初の形の法線（モデルのローカル座標。八面体の写像を 16 ビットずつ詰めた値）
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

// 粒子の間にあって、3 つの粒子の面に付いて行く頂点
struct ClothFollower
{
    uint3 particles;
    float follow;     // 布の動きに付いて行く割合（0 で、骨か持ち主の動きだけで決まる位置）
    float2 weights;   // 2 つ目と 3 つ目の粒子の重み（1 つ目は残り）
    uint modelVertex; // モデルの頂点の番号
    float3 offset;    // 面の上の点からのずれ（面の枠の (接線, 従法線, 法線) の成分）[m]
    float3 normal;    // 面の枠の成分
    float3 tangent;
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
    float clothGap;         // ほかの布と、自分の折り重なりから離れる距離（2 枚の layerDepth を足して使う。0 で離れない）[m]
    float layerDepth;       // 厚みのある服の、粒子の面から裏の面までの深さ [m]
    uint impulseBegin;      // 吹き飛ばす力の始まりと数
    uint impulseCount;
    uint3 padding;
};

// 1 点から外へ布を吹き飛ばす力
struct ClothImpulse
{
    float3 center; // 計算の座標
    float radius;  // 届く距離 [m]
    float speed;   // 中心で足す速さ [m/s]（届く距離の端で 0）
    float3 padding;
};

// 粒子が、近くの布の面から離れる動き
struct ClothSeparation
{
    float3 offset;   // 動かす量 [m]（離れなくてよければ 0）
    float padding0;
    float3 velocity; // 触れている所の、2 枚の布の平均の速さ [m/s]
    float padding1;
};

struct ClothPassConstants
{
    uint begin; // 処理するブロックの始まりと数（頂点を書く段では、頂点の始まりと数）
    uint count;
    float stepSeconds; // 1 回の時間と、この回の終わりの、フレームの中での位置（0〜1）。布ごとの値は gClothStep を使う
    float stepEnd;
    uint cloth;
    uint flags;
    float frameSeconds; // フレームで進める時間の合計 [s]
    float halfRateScale; // 半分の回数で進める布の、1 回の時間の倍率
    float gridCell; // 近くの布を探す格子の、マスの 1 辺 [m]
    uint gridMask;  // 格子の表の大きさ - 1（表の大きさは 2 の累乗）
    float nearGap;  // 布どうしを離す距離の、いちばん大きい値 [m]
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
StructuredBuffer<uint2> gClothBlocks : register(t8); // スレッドグループごとに処理する、連続した粒子か制約の始まりと数（数の上の桁は印）
StructuredBuffer<ClothFollower> gClothFollowers : register(t9);
StructuredBuffer<ClothImpulse> gClothImpulses : register(t10);

RWStructuredBuffer<float4> gClothStart : register(u0);     // この回の始めの位置（w は重さの逆数。固定は 0）
RWStructuredBuffer<float4> gClothPositions : register(u1); // この回で解いている位置
RWStructuredBuffer<float4> gClothVelocities : register(u2);
RWStructuredBuffer<int4> gClothOverflow : register(u3);    // グループに入らない制約の直しの合計（w は足した数）
RWStructuredBuffer<uint> gClothCounters : register(u4);    // 布ごとの、最初の形へ戻した粒子の数の合計
RWStructuredBuffer<ClothMeshVertex> gClothOutputVertices : register(u5);
RWStructuredBuffer<float4> gClothPreviousPositions : register(u6);
RWStructuredBuffer<ClothTarget> gClothTargets : register(u9);
RWStructuredBuffer<float4> gClothPreviousLocals : register(u10); // 1 フレーム前の粒子の位置（モデルのローカル座標）
RWStructuredBuffer<float4> gClothNormals : register(u11); // 粒子の法線（長さ 1。面がつぶれていれば 0）
RWStructuredBuffer<float4> gClothFollowerPositions : register(u12); // 付いて行く頂点の、最後に書いた位置（モデルのローカル座標）

RWStructuredBuffer<ClothSeparation> gClothSeparations : register(u16); // 回ごとの、布どうしの離れる動き

/// このスレッドの布の、1 回の時間 [s] と、この回の終わりの、フレームの中での位置（0〜1）。GetClothElement が決める
static float2 gClothStep = 0.0f;

/// @brief このスレッドが処理する粒子か制約の番号（無ければ kClothNoElement）
/// @param groupId ディスパッチの中のスレッドグループの番号
/// @param groupIndex スレッドグループの中のスレッドの番号
uint GetClothElement(uint groupId, uint groupIndex)
{
    const uint2 block = gClothBlocks[gClothPass.begin + groupId];
    const bool isHalfRate = (block.y & kClothBlockHalfRate) != 0;
    gClothStep = float2(gClothPass.stepSeconds, gClothPass.stepEnd) * (isHalfRate ? gClothPass.halfRateScale : 1.0f);
    return groupIndex < (block.y & ~kClothBlockHalfRate) ? block.x + groupIndex : kClothNoElement;
}

bool IsClothPinned(ClothParticle particle)
{
    return (particle.flags & kClothParticlePinned) != 0;
}

/// @brief この回の終わりの、粒子が付いていく先の位置
float3 GetClothTargetPosition(ClothTarget target)
{
    return lerp(target.from, target.to, gClothStep.y);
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
