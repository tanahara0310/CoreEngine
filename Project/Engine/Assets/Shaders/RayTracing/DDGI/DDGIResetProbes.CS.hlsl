// ============================================================
// 動く光の照り返し（DDGI）：点の状態を「まだ一度も測っていない」に戻す
// 1 スレッド = 1 点。ずらした量を 0、測り直した回数を 0 にする（回数 0 の点は読む側が数えない）。
// ============================================================

cbuffer DDGIResetConstants : register(b0)
{
    uint gAtlasWidth;  // 点の状態の画像の幅（点の数）
    uint gAtlasHeight; // 点の状態の画像の高さ（点の数）
    uint gPad0_;
    uint gPad1_;
};

RWTexture2D<float4> gDDGIProbeData : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= gAtlasWidth || dispatchThreadId.y >= gAtlasHeight)
    {
        return;
    }
    gDDGIProbeData[dispatchThreadId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
}
