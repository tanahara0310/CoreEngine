// SceneColor.hlsli
// 画面の色を読む（シェーダーグラフの Scene Color。3D と粒）。
// 半透明を描く前の画面の色（HDR）の写しを読む。読めない所（3D の不透明・プレビュー）には、
// エンジンが代わりのテクスチャを差す。
// 使わなければ資源は DXIL に残らない。
#ifndef SCENE_COLOR_HLSLI
#define SCENE_COLOR_HLSLI

Texture2D<float4> gSceneColorTexture : register(t1, space4);

/// @brief 画面の UV（0〜1・左上が原点）の色（隣の 4 画素を線形に混ぜる）
float3 SceneColorSample(float2 uv)
{
    uint width;
    uint height;
    gSceneColorTexture.GetDimensions(width, height);
    const int2 size = int2(max(width, 1u), max(height, 1u));
    const float2 position = uv * float2(size) - 0.5f;
    const float2 cell = floor(position);
    const float2 blend = position - cell;
    const int2 first = clamp(int2(cell), int2(0, 0), size - 1);
    const int2 second = clamp(int2(cell) + 1, int2(0, 0), size - 1);
    const float3 topLeft = gSceneColorTexture.Load(int3(first.x, first.y, 0)).rgb;
    const float3 topRight = gSceneColorTexture.Load(int3(second.x, first.y, 0)).rgb;
    const float3 bottomLeft = gSceneColorTexture.Load(int3(first.x, second.y, 0)).rgb;
    const float3 bottomRight = gSceneColorTexture.Load(int3(second.x, second.y, 0)).rgb;
    return lerp(lerp(topLeft, topRight, blend.x), lerp(bottomLeft, bottomRight, blend.x), blend.y);
}

#endif // SCENE_COLOR_HLSLI
