#ifndef MANY_LIGHTS_LOTTERY_HLSLI
#define MANY_LIGHTS_LOTTERY_HLSLI

// ============================================================
// 大量のライトの照明：明るさに比例した割合でライトを選ぶくじ
// ============================================================

/// @brief 同時に 4 本引くくじ
struct Lottery
{
    uint4 ticket;
    float4 weight;
    float4 random;
};

Lottery BeginLottery(float4 random)
{
    Lottery lottery;
    lottery.ticket = 0u.xxxx;
    lottery.weight = 0.0f.xxxx;
    lottery.random = random;
    return lottery;
}

/// @brief ライトを 1 灯加える（それまでの全部との明るさの割合で当たりを入れ替え、乱数は使った分を伸ばして使い回す）
void AddToLottery(inout Lottery lottery, uint ticket, float weight, float weightSum)
{
    const float chance = weight / weightSum;
    const bool4 wins = lottery.random < chance.xxxx;
    lottery.ticket = select(wins, ticket.xxxx, lottery.ticket);
    lottery.weight = select(wins, weight.xxxx, lottery.weight);
    lottery.random = min(select(wins, lottery.random / chance, (lottery.random - chance) / max(1.0f - chance, 1.0e-7f)),
        0.99999994f);
}

#endif // MANY_LIGHTS_LOTTERY_HLSLI
