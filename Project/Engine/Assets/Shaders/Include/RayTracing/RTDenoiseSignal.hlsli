#ifndef RT_DENOISE_SIGNAL_HLSLI
#define RT_DENOISE_SIGNAL_HLSLI

// ============================================================
// RTDenoiser へ渡す生の信号 (値, レイの本数) の本数の欄に、動く物に当たった印を重ねる。
// 印のある画素は本数に kRTDenoiseMovingHitOffset を足す（本数はこれより少ないこと）。
// ============================================================

static const float kRTDenoiseMovingHitOffset = 256.0f;

/// @brief 本数の欄に書く値（movingHit なら印を重ねる）
float EncodeRTDenoiseRayCount(float rayCount, bool movingHit)
{
    return rayCount + (movingHit ? kRTDenoiseMovingHitOffset : 0.0f);
}

/// @brief 本数の欄に印があるか
bool IsRTDenoiseMovingHit(float encoded)
{
    return encoded >= kRTDenoiseMovingHitOffset;
}

/// @brief 本数の欄から印を外した本数
float DecodeRTDenoiseRayCount(float encoded)
{
    return IsRTDenoiseMovingHit(encoded) ? encoded - kRTDenoiseMovingHitOffset : encoded;
}

#endif // RT_DENOISE_SIGNAL_HLSLI
