#ifndef RAIN_DROP_HLSLI
#define RAIN_DROP_HLSLI

/// @brief 雨粒と水はねの、頂点からピクセルへ渡す値
struct RainDropVertex
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;                      // 四角形の中の位置 [0,1]
    nointerpolation float4 color : COLOR0;      // 光の色と濃さ
    nointerpolation float2 variation : TEXCOORD1; // 粒ごとの乱数と、始まってからの割合
};

#endif // RAIN_DROP_HLSLI
