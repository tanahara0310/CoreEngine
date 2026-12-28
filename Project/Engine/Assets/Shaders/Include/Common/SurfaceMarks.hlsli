#ifndef SURFACE_MARKS_HLSLI
#define SURFACE_MARKS_HLSLI

// ============================================================
// G バッファの motionVector.b に書く、面の印（当てはまる物を足し合わせて書く）
// ============================================================

static const float kSurfaceMarkDeforming = 1.0f / 32.0f;   // 毎フレーム形が変わる面（布・揺れる木）
static const float kSurfaceMarkRejectsRain = 1.0f / 16.0f; // 雨に濡れない面
static const float kSurfaceMarkRejectsDecals = 1.0f / 4.0f; // デカールを受けない面

/// @brief 印が付いているか
/// @param marks motionVector.b の値
bool HasSurfaceMark(float marks, float mark)
{
    return ((uint)floor(marks / mark) & 1u) != 0;
}

#endif // SURFACE_MARKS_HLSLI
