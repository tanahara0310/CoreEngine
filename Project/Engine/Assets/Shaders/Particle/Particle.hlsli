struct VertexShaderOutput
{
    float32_t4 position : SV_POSITION;
    float32_t2 texcoord : TEXCOORD0;
    float32_t3 normal : NORMAL0;
    float32_t4 color : COLOR0;
    float32_t3 worldPosition : POSITION0; // フォグ適用に使う（FogForward.hlsli の ApplyForwardFog）
    float32_t2 nextTexcoord : TEXCOORD1;  // 連番の絵の次のコマの UV
    float32_t frameBlend : TEXCOORD2;     // 次のコマを混ぜる割合（0 なら混ぜない）
    float32_t2 quadTexcoord : TEXCOORD3;  // 板ポリの UV（0〜1・連番の絵を当てる前）
    float32_t4 life : TEXCOORD4;          // x: 寿命の割合・y: 年齢（秒）・z: 粒の乱数・w: 予備
    float32_t2 custom : TEXCOORD5;        // 材質へ渡す 2 つの値（寿命で変わる）
    float32_t3 light : TEXCOORD6;         // 粒の色に掛ける、届いた光の明るさ（光を受けない粒は 1）
};

// 粒 1 つの描画データ（C++ の ParticleForGPU と GpuParticle.hlsli の GpuParticleInstance と一致させる）
struct ParticleForGPU
{
    float32_t4x4 WVP;
    float32_t4x4 World;
    float32_t4 Color;
    float32_t4 Life;   // x: 寿命の割合（0〜1）・y: 年齢（秒）・z: 粒の乱数（0〜1）・w: 予備
    float32_t4 Custom; // xy: 材質へ渡す 2 つの値・zw: 予備
};

// 描画ごとの値（C++ の ParticleDrawParams と一致させる）
struct ParticleDrawParams
{
    uint32_t flipbookColumns;
    uint32_t flipbookRows;
    uint32_t flipbookMode;   // 0: 寿命に合わせる・1: 1 秒のコマ数・2: 始めに乱数で 1 コマ
    uint32_t flipbookBlend;  // 1 なら次のコマと混ぜる
    float32_t flipbookFramesPerSecond;
    float32_t softness;      // 後ろの物との距離がこれより近い所を薄くする（m・0 なら薄くしない）
    float32_t time;          // 起動からの時間（秒）
    float32_t unscaledTime;  // 時間の倍率を掛けない時間（秒）
    float32_t deltaTime;     // 前のフレームからの時間（秒）
    uint32_t ribbon;         // 1 ならリボン：インスタンスは帯の区間で、gParticle は帯の点（RibbonPoint の形）
    uint32_t receiveLight;   // 1 ならシーンのライトと空の光で照らす
    float32_t padding;
};

// リボンの点の描画データ（ParticleForGPU に詰める。C++ の ParticleRenderDataBuilder::BuildRibbonData と一致させる）
//   WVP: ビュー × 射影
//   World[0].xyz: 帯の V = 0 の縁・World[1].xyz: V = 1 の縁
//   World[0].w: 1 なら、この点から次の点までの面がカメラに背を向けている
//   World[2].xyz: 面の向き・World[2].w: 長さの向きの U
//   World[3].xyz: 点の位置

static const uint32_t kFlipbookLifetime = 0;
static const uint32_t kFlipbookFramesPerSecond = 1;
static const uint32_t kFlipbookRandomFrame = 2;

/// @brief コマ番号 frame の UV（uv は板ポリの 0〜1）
float32_t2 FlipbookCellUV(float32_t2 uv, uint32_t frame, uint32_t columns, uint32_t rows)
{
    const float32_t2 cell = float32_t2(frame % columns, frame / columns);
    return (cell + uv) / float32_t2(columns, rows);
}

/// @brief 連番の絵のコマを決め、今のコマの UV・次のコマの UV・混ぜる割合を書く
void ApplyFlipbook(ParticleDrawParams draw, float32_t4 life, float32_t2 uv,
    out float32_t2 texcoord, out float32_t2 nextTexcoord, out float32_t frameBlend)
{
    const uint32_t columns = max(draw.flipbookColumns, 1u);
    const uint32_t rows = max(draw.flipbookRows, 1u);
    const uint32_t frameCount = columns * rows;
    texcoord = uv;
    nextTexcoord = uv;
    frameBlend = 0.0f;
    if (frameCount <= 1u)
    {
        return;
    }

    uint32_t frame = 0u;
    uint32_t next = 0u;
    float32_t blend = 0.0f;
    if (draw.flipbookMode == kFlipbookRandomFrame)
    {
        frame = min(uint32_t(life.z * float32_t(frameCount)), frameCount - 1u);
        next = frame;
    }
    else if (draw.flipbookMode == kFlipbookFramesPerSecond)
    {
        const float32_t position = max(life.y * draw.flipbookFramesPerSecond, 0.0f);
        frame = uint32_t(position) % frameCount;
        next = (frame + 1u) % frameCount;
        blend = frac(position);
    }
    else
    {
        const float32_t position = saturate(life.x) * float32_t(frameCount);
        frame = min(uint32_t(position), frameCount - 1u);
        next = min(frame + 1u, frameCount - 1u);
        blend = position - float32_t(frame);
    }

    texcoord = FlipbookCellUV(uv, frame, columns, rows);
    nextTexcoord = FlipbookCellUV(uv, next, columns, rows);
    frameBlend = (draw.flipbookBlend != 0u && next != frame) ? saturate(blend) : 0.0f;
}
