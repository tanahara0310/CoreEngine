#ifndef SOURCE_COORD_HLSLI
#define SOURCE_COORD_HLSLI

/// @brief 画面の画素の番号を、大きさの違う絵で同じ場所にある画素の番号へ直す（大きさが同じなら同じ番号になる）
/// @param coord 画面の画素の番号
/// @param screenSize 画面の大きさ [画素]
/// @param sourceSize 読む絵の大きさ [画素]
int2 ToSourceCoord(int2 coord, uint2 screenSize, uint2 sourceSize)
{
    return int2(min((uint2(coord) * 2u + 1u) * sourceSize / (screenSize * 2u), sourceSize - 1u));
}

#endif // SOURCE_COORD_HLSLI
