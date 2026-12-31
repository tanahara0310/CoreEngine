#ifndef LIGHT_GRID_HLSLI
#define LIGHT_GRID_HLSLI

// ============================================================
// ライトの格子（空間を升に分け、升ごとに届くライトを印で持つ）
// 画面用   : 画面の升 × 奥行きの段。画面に写る点が引く
// まわり用 : カメラを囲む立方体を、外側ほど粗く重ねた物。画面の外の点も引く
// 升 1 つは kLightGridCellStride 語。先頭の語は「どの語に印があるか」、続く語は 1 ビットが 1 灯。
// ビットの番号はライトの番号の列（list）の添字で、列の中身がライトの表の行の番号になる。
// C++ 側 LightGrid.h と値を一致させる
// ============================================================

#include "LightStructures.hlsli"

static const uint kLightGridMaxLights = 1024u;
static const uint kLightGridMaskWords = kLightGridMaxLights / 32u;
static const uint kLightGridCellStride = kLightGridMaskWords + 1u;

/// @brief まわり用の格子の 1 辺の升の数
static const uint kWorldLightGridSize = 16u;
/// @brief まわり用の格子の段の数
static const uint kWorldLightGridLevels = 6u;
/// @brief まわり用の格子の、いちばん細かい段の升の 1 辺 [m]
static const float kWorldLightGridCellSize = 2.0f;

/// @brief 升が無いことを表す値
static const uint kNoLightGridCell = 0xFFFFFFFFu;

/// @brief 画面用の格子で、画面の位置と奥行きから、升の先頭の語の番号を求める（画面の外は端の升を使う）
/// @param uv 画面の UV
/// @param viewZ カメラからの奥行き [m]
uint ScreenLightGridCellAt(LightCounts counts, float2 uv, float viewZ)
{
    const int3 cell = int3(int2(floor(clamp(uv, -1.0f, 2.0f) * counts.gridTileScale)),
        int(floor(log2(max(viewZ, 1.0e-4f)) * counts.gridSliceScale + counts.gridSliceBias)));
    const uint3 clamped = uint3(clamp(cell, int3(0, 0, 0), int3(counts.gridSize) - 1));
    return ((clamped.z * counts.gridSize.y + clamped.y) * counts.gridSize.x + clamped.x) * kLightGridCellStride;
}

/// @brief 画面用の格子で、点が入る升の先頭の語の番号（画面の外の点は端の升を使う）
uint ScreenLightGridCell(LightCounts counts, float3 position)
{
    const float4 clip = mul(float4(position, 1.0f), counts.gridViewProj);
    const float2 ndc = clip.xy / max(clip.w, 1.0e-4f);
    const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    return ScreenLightGridCellAt(counts, uv, dot(float4(position, 1.0f), counts.gridViewZ));
}

/// @brief まわり用の格子で、点が入る升の先頭の語の番号
/// @param center 格子の中心（格子を作ったときのカメラの位置）
/// @return 格子の外なら kNoLightGridCell
uint WorldLightGridCell(float3 center, float3 position)
{
    const float3 offset = position - center;
    const float reach = max(max(abs(offset.x), abs(offset.y)), abs(offset.z));
    const float finestReach = kWorldLightGridCellSize * float(kWorldLightGridSize / 2u);
    const uint level = uint(max(ceil(log2(max(reach, 1.0e-4f) / finestReach)), 0.0f));
    if (level >= kWorldLightGridLevels)
    {
        return kNoLightGridCell;
    }
    const float cellSize = kWorldLightGridCellSize * float(1u << level);
    const uint3 cell = uint3(clamp(
        int3(floor(offset / cellSize)) + int(kWorldLightGridSize / 2u), 0, int(kWorldLightGridSize) - 1));
    return (((level * kWorldLightGridSize + cell.z) * kWorldLightGridSize + cell.y) * kWorldLightGridSize + cell.x)
        * kLightGridCellStride;
}

/// @brief 升のライトを 1 灯ずつ取り出している途中の位置
struct LightGridCursor
{
    uint cell;      // 升の先頭の語の番号
    uint wordsLeft; // まだ見ていない語の印
    uint wordIndex; // 見ている語の番号
    uint lightsLeft; // 見ている語の、まだ取り出していないライトの印
};

/// @brief 升のライトを取り出し始める
/// @param cell ScreenLightGridCell か WorldLightGridCell の値
LightGridCursor BeginLightGridCell(StructuredBuffer<uint> cells, uint cell)
{
    LightGridCursor cursor;
    cursor.cell = cell;
    cursor.wordsLeft = (cell != kNoLightGridCell) ? cells[cell] : 0u;
    cursor.wordIndex = 0u;
    cursor.lightsLeft = 0u;
    return cursor;
}

/// @brief 画面に写る点の升のライトを取り出し始める（格子にライトが無いフレームは何も出ない）
LightGridCursor BeginScreenLightGrid(StructuredBuffer<uint> cells, LightCounts counts, float3 position)
{
    return BeginLightGridCell(cells, counts.gridLightCount != 0u ? ScreenLightGridCell(counts, position) : kNoLightGridCell);
}

/// @brief 次のライトを取り出す
/// @param outListIndex ライトの番号の列の添字
/// @return もう無ければ false
bool NextGridLight(StructuredBuffer<uint> cells, inout LightGridCursor cursor, out uint outListIndex)
{
    outListIndex = 0u;
    if (cursor.lightsLeft == 0u)
    {
        if (cursor.wordsLeft == 0u)
        {
            return false;
        }
        cursor.wordIndex = firstbitlow(cursor.wordsLeft);
        cursor.wordsLeft &= cursor.wordsLeft - 1u;
        cursor.lightsLeft = cells[cursor.cell + 1u + cursor.wordIndex];
    }
    outListIndex = cursor.wordIndex * 32u + firstbitlow(cursor.lightsLeft);
    cursor.lightsLeft &= cursor.lightsLeft - 1u;
    return true;
}

/// @brief 升に入っているライトの数
uint CountGridLights(StructuredBuffer<uint> cells, uint cell)
{
    uint count = 0u;
    LightGridCursor cursor = BeginLightGridCell(cells, cell);
    while (cursor.wordsLeft != 0u)
    {
        count += countbits(cells[cell + 1u + firstbitlow(cursor.wordsLeft)]);
        cursor.wordsLeft &= cursor.wordsLeft - 1u;
    }
    return count;
}

#endif // LIGHT_GRID_HLSLI
