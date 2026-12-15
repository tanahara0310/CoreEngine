// GalleryVfx.hlsli
// パターン集のエフェクトの材質が使う関数。シェーダーグラフの Custom Function（種類 File）から呼ぶ。
// UV は板の左上が (0, 0)・右下が (1, 1)。Open は 0 で閉じ、1 で開いた状態。
#ifndef GALLERY_VFX_HLSLI
#define GALLERY_VFX_HLSLI

#include "ShaderGraphLibrary.hlsli"

static const float kGalTau = 6.2831853f;

/// @brief 点を原点のまわりに回す
float2 GalRotate(float2 p, float angle)
{
    float s = sin(angle);
    float c = cos(angle);
    return float2(p.x * c - p.y * s, p.x * s + p.y * c);
}

/// @brief 円のまわりに流れる筋のノイズ（角度が 1 周する所に継ぎ目を出さない）
/// @param angle 角度（ラジアン）
/// @param count 1 周に並ぶ筋の数
/// @param across 中心から外への座標
float GalStreak(float angle, float count, float across)
{
    float turn = frac(angle / kGalTau + 0.5f);
    float a = SG_GradientNoise(float2(turn * count, across), 1.0f);
    float b = SG_GradientNoise(float2(frac(turn + 0.5f) * count + 31.7f, across), 1.0f);
    return lerp(a, b, smoothstep(0.3f, 0.5f, abs(turn - 0.5f)));
}

/// @brief 六角形の格子。xy はマスの中心から見た位置、zw はマスの番号
float4 GalHexCell(float2 p)
{
    const float2 size = float2(1.0f, 1.7320508f);
    float4 center = floor(float4(p, p - float2(0.5f, 1.0f)) / size.xyxy) + 0.5f;
    float4 local = float4(p - center.xy * size, p - (center.zw + 0.5f) * size);
    return dot(local.xy, local.xy) < dot(local.zw, local.zw)
        ? float4(local.xy, center.xy) : float4(local.zw, center.zw + 0.5f);
}

/// @brief 六角形の中心からの距離（辺の上で 0.5）
float GalHexDistance(float2 p)
{
    p = abs(p);
    return max(dot(p, float2(0.5f, 0.8660254f)), p.x);
}

/// @brief 平らな板の上に、筒の手前と奥の面を流れる模様を作る
/// @return x は濃さ、y は明るさ
float2 GalTube(float2 uv, float time, float grow, float narrow, float turns, float rise, float spin, float twist,
    float cut, float sway, float soft, float edge)
{
    float y = 1.0f - uv.y;
    float width = lerp(narrow, 1.0f, pow(saturate(y), 1.4f));
    float bend = (sin(y * 5.0f - time * 3.1f) + 0.6f * sin(y * 9.0f + time * 4.3f)) * 0.06f * y * sway;
    float x = ((uv.x - 0.5f) * 2.0f - bend) / max(width, 1.0e-3f);
    if (abs(x) >= 1.0f)
    {
        return 0.0f;
    }
    float around = asin(x) / kGalTau;
    float2 front = float2((around + time * spin + y * twist) * turns, y * 2.1f - time * rise);
    float2 back = float2((0.5f - around + time * spin + y * twist) * turns + 7.3f, y * 2.1f - time * rise);
    float nearFace = SG_GradientNoise(front, 1.0f) * 0.62f + SG_GradientNoise(front * float2(2.3f, 2.6f), 1.0f) * 0.38f;
    float farFace = SG_GradientNoise(back, 1.0f) * 0.62f + SG_GradientNoise(back * float2(2.3f, 2.6f), 1.0f) * 0.38f;
    float density = smoothstep(cut, cut + edge, nearFace) + 0.45f * smoothstep(cut + 0.05f, cut + 0.07f + edge, farFace);
    float rim = 1.0f + 0.8f * pow(abs(x), 3.0f);
    float top = smoothstep(grow, grow - soft, y + (1.0f - nearFace) * 0.3f * (1.0f - soft));
    float bottom = smoothstep(0.0f, 0.06f, y);
    float side = smoothstep(1.0f, 0.82f, abs(x));
    return float2(saturate(density * rim) * top * bottom * side, nearFace * rim);
}

// ===== 円く広がる絵（霜・陣） =====

/// @brief 絵を中心から外へ現す。縁はノイズで崩し、Melt を上げると細かく消える
void RadialReveal_float(float2 UV, float Open, float Melt, float Rough, out float Show, out float Edge)
{
    float r = length(UV - 0.5f) * 2.0f;
    float n = SG_GradientNoise(UV, 9.0f);
    float front = Open * (1.05f + Rough) - r - n * Rough;
    Show = saturate(front * 14.0f) * smoothstep(Melt * 1.25f - 0.2f, Melt * 1.25f, SG_GradientNoise(UV + 3.7f, 14.0f) + 0.001f);
    Edge = exp(-abs(front) * 16.0f) * step(0.01f, Open) * step(Open, 0.985f);
}

// ===== 氷 =====

/// @brief 結晶の絵を下へずらし、床から突き出すように見せる
void IceSheetUV_float(float2 FlipUV, float2 UV, float Grow, out float2 SheetUV, out float Mask)
{
    float shift = 1.0f - Grow;
    SheetUV = FlipUV - float2(0.0f, shift);
    Mask = step(shift, UV.y);
}

/// @brief 面の明るさで、後ろの画面を読む位置をずらす
void IceRefract_float(float2 PixelUV, float4 Tex, out float2 SceneUV)
{
    SceneUV = saturate(PixelUV + (Tex.rb - float2(0.35f, 0.15f)) * float2(0.05f, 0.035f) * Tex.a);
}

/// @brief 後ろの景色・面の明るさ・稜線の光を重ねて氷の色を作る
void IceShade_float(float2 UV, float4 Tex, float3 Scene, float3 Tint, float Mask, float Melt, float Life, float Rand,
    out float3 Color, out float Alpha)
{
    float root = smoothstep(0.45f, 1.0f, UV.y);
    float facet = Tex.r * Tex.r;
    float3 body = Scene * float3(0.62f, 0.86f, 1.0f) * 0.8f + Tint * (0.07f + facet * 0.62f + Tex.b * 0.28f);
    body = lerp(body, Tint * (0.45f + 0.5f * Tex.r), root * 0.55f);
    float sweep = UV.x * 0.55f + UV.y - (Life * 5.0f + Rand * 0.8f) + 0.6f;
    float glint = exp(-sweep * sweep * 90.0f);
    Color = body + Tint * Tex.g * 1.5f + Tint * glint * (0.5f + 2.0f * Tex.r);
    float cellDistance;
    float cell;
    SG_Voronoi(UV * float2(1.0f, 2.0f) + Rand * 5.0f, 2.0f, 5.0f, cellDistance, cell);
    float left = cell - Melt * 1.1f + 0.05f;
    Color += Tint * 4.0f * exp(-abs(left) * 22.0f) * step(0.01f, Melt);
    Alpha = saturate(Tex.a * Mask * (0.86f + 0.14f * Tex.g)) * step(0.0f, left);
}

// ===== 筒の流れ（竜巻・水柱・光の壁） =====

/// @brief 筒の表面を流れる模様
void TubeFlow_float(float2 UV, float Time, float Grow, float Narrow, float Turns, float Rise, float Spin, float Twist,
    float Cut, float Sway, float Soft, float Edge, out float Shade, out float Density)
{
    float2 tube = GalTube(UV, Time, Grow, Narrow, Turns, Rise, Spin, Twist, Cut, Sway, Soft, Edge);
    Density = tube.x;
    Shade = lerp(0.45f, 1.6f, saturate(tube.y));
}

/// @brief 水の柱。厚い所は深い色、薄い所と上の縁は白い泡にする
void WaterTube_float(float2 UV, float Time, float Grow, float Fade, float3 Deep, float3 Foam, out float3 Color, out float Alpha)
{
    float2 body = GalTube(UV, Time, Grow, 0.72f, 9.0f, 3.0f, 0.12f, 0.15f, 0.10f, 0.5f, 0.14f, 0.4f);
    float2 streak = GalTube(UV, Time * 1.3f + 4.0f, Grow, 0.72f, 27.0f, 4.2f, 0.12f, 0.15f, 0.53f, 0.5f, 0.14f, 0.3f);
    float y = 1.0f - UV.y;
    float crest = smoothstep(0.30f, 0.04f, Grow - y);
    float white = saturate(streak.x * 0.85f + crest * 0.7f + smoothstep(0.16f, 0.0f, y) * 0.6f);
    Color = lerp(Deep * (0.35f + 1.5f * body.y * body.y), Foam, white);
    float torn = SG_GradientNoise(float2(UV.x * 5.0f, UV.y * 7.0f + Time * 2.0f), 1.0f);
    Alpha = saturate(body.x * 0.62f + white * body.x) * smoothstep(Fade * 1.3f - 0.3f, Fade * 1.3f, torn + 0.001f);
}

/// @brief 水たまりに広がる輪の波
void WaterRipple_float(float2 UV, float Time, float Open, float3 Deep, float3 Foam, out float3 Color, out float Alpha)
{
    float2 p = (UV - 0.5f) * 2.0f;
    float n = SG_GradientNoise(p * 2.5f + Time * 0.25f, 1.0f);
    float r = length(p) + (n - 0.5f) * 0.26f;
    float wave = sin(r * 34.0f - Time * 11.0f);
    float crest = pow(saturate(wave * 0.5f + 0.5f), 7.0f) * smoothstep(0.95f, 0.3f, r) * (0.35f + 0.9f * n);
    float fine = pow(saturate(1.0f - abs(SG_GradientNoise(p * 7.0f - Time * 0.6f, 1.0f) - 0.5f) * 6.0f), 2.0f);
    float inside = smoothstep(Open, Open - 0.16f, r);
    Color = Deep * (0.5f + 0.5f * n) + Foam * (crest * 0.9f + fine * 0.22f);
    Alpha = inside * saturate(0.62f + crest);
}

// ===== ブラックホール =====

/// @brief 中心ほど速く回る光の円盤。Side が負なら板の上半分、正なら下半分だけを描く
void AccretionDisk_float(float2 UV, float Time, float Open, float Side, out float3 Color, out float Alpha)
{
    float2 p = (UV - 0.5f) * 2.0f;
    float r = length(p) / max(Open, 0.02f);
    float angle = atan2(p.y, p.x);
    float flow = 0.0f;
    for (int i = 0; i < 2; ++i)
    {
        float phase = frac(Time * 0.24f + i * 0.5f);
        float weight = 1.0f - abs(phase * 2.0f - 1.0f);
        float a = angle - (phase - 0.5f) * 5.0f / (r + 0.2f) + 2.8f * log(r + 0.08f);
        flow += weight * (GalStreak(a, 5.0f, r * 9.0f + i * 9.1f) * 0.6f + GalStreak(a, 13.0f, r * 24.0f + i * 4.7f) * 0.4f);
    }
    float body = smoothstep(0.30f, 0.40f, r) * smoothstep(1.0f, 0.5f, r);
    float heat = saturate(1.0f - (r - 0.34f) / 0.48f);
    float inner = exp(-pow((r - 0.385f) / 0.03f, 2.0f));
    Color = lerp(float3(0.34f, 0.14f, 1.15f), float3(2.5f, 0.85f, 0.42f), smoothstep(0.0f, 0.62f, heat));
    Color = lerp(Color, float3(4.0f, 3.1f, 2.4f), pow(heat, 3.0f));
    Color *= 1.0f - 0.45f * cos(angle);
    float half_ = Side < 0.0f ? smoothstep(0.505f, 0.495f, UV.y) : (Side > 0.0f ? smoothstep(0.495f, 0.505f, UV.y) : 1.0f);
    Alpha = saturate(saturate((flow - 0.34f) * 2.8f) * body + inner * 0.75f) * half_;
}

/// @brief 光を通さない球。Part が 0 なら黒い穴、1 なら縁の光の輪と、回り込んで見える円盤の弧
void EventHorizon_float(float2 UV, float Time, float Open, float Part, out float3 Color, out float Alpha)
{
    float2 p = (UV - 0.5f) * 2.0f;
    float r = length(p);
    float radius = 0.5f * Open;
    if (Part < 0.5f)
    {
        Color = 0.0f;
        Alpha = smoothstep(radius, radius - 0.02f, r);
        return;
    }
    float x = r - radius;
    float angle = atan2(p.y, p.x);
    float thin = exp(-pow((x - 0.006f) / 0.011f, 2.0f));
    float streak = GalStreak(angle - Time * 0.9f, 9.0f, r * 16.0f);
    float arc = exp(-pow((x - 0.085f * Open) / (0.045f * Open + 0.001f), 2.0f)) * (0.35f + 0.9f * streak) * (0.35f + 0.65f * abs(sin(angle)));
    float halo = exp(-max(x, 0.0f) / 0.11f) * smoothstep(-0.01f, 0.01f, x) * smoothstep(1.0f, 0.7f, r);
    Color = float3(4.2f, 3.2f, 2.4f) * thin + float3(2.4f, 0.95f, 0.5f) * arc + float3(0.5f, 0.2f, 1.1f) * halo * 0.35f;
    Alpha = saturate(thin + arc + halo * 0.6f) * step(0.02f, Open);
}

/// @brief 後ろの画面を、板の中心へ引き込みながら回してゆがめる
void LensPull_float(float2 UV, float2 PixelUV, float2 TexelSize, float Strength, out float2 SceneUV, out float Mask)
{
    float2 p = (UV - 0.5f) * 2.0f;
    float r = length(p);
    float falloff = smoothstep(1.0f, 0.2f, r);
    float2 moved = GalRotate(p, falloff * Strength * 1.6f) * (1.0f + falloff * Strength * 1.4f);
    float2 shift = (moved - p) * 0.5f;
    float2 dx = ddx(UV);
    float2 dy = ddy(UV);
    float area = dx.x * dy.y - dy.x * dx.y;
    float2 pixels = abs(area) > 1.0e-9f
        ? float2(dy.y * shift.x - dy.x * shift.y, dx.x * shift.y - dx.y * shift.x) / area : 0.0f;
    SceneUV = saturate(PixelUV + pixels * TexelSize);
    Mask = smoothstep(1.0f, 0.85f, r);
}

// ===== 盾 =====

/// @brief 板を球と見立てて六角形の格子を貼る。Part が 0 なら盾の本体、1〜3 なら当たった所から広がる波
void HexShield_float(float2 UV, float Time, float Open, float Part, out float Light, out float Film)
{
    Light = 0.0f;
    Film = 0.0f;
    float2 p = (UV - 0.5f) * float2(2.0f, -2.0f);
    float r = length(p);
    if (r >= 1.0f)
    {
        return;
    }
    float3 n = float3(p, sqrt(1.0f - r * r));
    float4 cell = GalHexCell(GalRotate(p / (1.0f + n.z), 0.25f) * 7.0f);
    float distance_ = GalHexDistance(cell.xy);
    float line_ = smoothstep(0.415f, 0.475f, distance_);
    float random = SG_Hash21(cell.zw + 17.0f);
    if (Part > 0.5f)
    {
        float3 hit = Part < 1.5f ? float3(0.62f, 0.45f, 0.64f) : (Part < 2.5f ? float3(-0.72f, 0.30f, 0.62f) : float3(0.12f, 0.66f, 0.74f));
        float away = acos(clamp(dot(n, normalize(hit)), -1.0f, 1.0f));
        float left = 1.0f - Open;
        float wave = exp(-pow((away - Open * 1.9f) / 0.2f, 2.0f)) * left;
        float near_ = exp(-away * 4.0f) * left * left;
        Light = (line_ * 1.6f + 0.35f + 0.5f * random) * (wave + near_ * 2.0f);
        return;
    }
    float order = saturate(n.y * 0.5f + 0.5f) * 0.72f + random * 0.22f;
    float open = Open * 1.08f;
    float on = smoothstep(order, order + 0.05f, open);
    float spark = exp(-max(open - order, 0.0f) * 13.0f) * on;
    float rim = pow(1.0f - n.z, 2.2f);
    float4 backCell = GalHexCell(GalRotate(p / (1.0f + n.z), -0.2f) * 7.0f + 3.3f);
    float backLine = smoothstep(0.43f, 0.48f, GalHexDistance(backCell.xy));
    float breathe = 0.6f + 0.4f * sin(Time * 2.2f + random * kGalTau);
    Light = on * (line_ * (0.5f + 0.35f * breathe) + backLine * 0.05f + rim * 1.1f) + spark * 2.2f;
    Film = on * (0.008f + 0.022f * random * breathe + rim * 0.15f);
}

// ===== ポータル =====

/// @brief 別の空が見える丸い穴と、火花の縁
void PortalSwirl_float(float2 UV, float Time, float Open, out float3 Color, out float Alpha)
{
    float2 p = (UV - 0.5f) * 2.0f;
    float angle = atan2(p.y, p.x);
    float r = length(p) / max(0.84f * Open, 0.01f);
    float edge = r + (GalStreak(angle + Time * 1.3f, 14.0f, Time * 0.8f) - 0.5f) * 0.07f;
    float inside = smoothstep(1.0f, 0.97f, edge);
    float2 q = GalRotate(p / max(Open, 0.01f), 3.4f * (1.0f - saturate(r)) - Time * 0.55f);
    float cloud = SG_GradientNoise(q * 2.4f + 5.0f, 1.0f) * 0.65f + SG_GradientNoise(q * 6.0f, 1.0f) * 0.35f;
    float veil = SG_GradientNoise(q * 3.3f + 11.0f, 1.0f);
    float3 sky = lerp(float3(0.004f, 0.012f, 0.06f), float3(0.04f, 0.20f, 0.70f), smoothstep(0.38f, 0.85f, cloud));
    sky += float3(0.75f, 0.16f, 1.0f) * pow(saturate(veil * 1.35f - 0.2f), 3.0f);
    sky += float3(0.45f, 0.75f, 1.5f) * exp(-r * r * 22.0f) * 0.9f;
    float2 grid = q * 17.0f;
    float2 star = floor(grid);
    float starRandom = SG_Hash21(star);
    float2 starAt = frac(grid) - 0.5f - (SG_Hash22(star) - 0.5f) * 0.6f;
    sky += step(0.80f, starRandom) * exp(-dot(starAt, starAt) * 130.0f) * (0.6f + 0.8f * sin(Time * 5.0f + starRandom * 60.0f)) * 2.2f;
    float flame = 0.45f + 1.1f * GalStreak(angle + Time * 2.4f, 22.0f, r * 3.0f - Time * 1.5f);
    float ring = exp(-pow((edge - 1.0f) / 0.028f, 2.0f)) + 0.45f * exp(-abs(edge - 1.0f) / 0.07f);
    Color = sky * inside * 0.55f + float3(1.7f, 0.56f, 0.09f) * ring * flame;
    Alpha = saturate(inside + ring * flame) * step(0.02f, Open);
}

// ===== ビーム =====

/// @brief 根元（板の下）から先へ伸びる光の束。縁はノイズで荒らし、芯を白くする
void BeamCore_float(float2 UV, float Time, float Open, float Width, out float Outer, out float Core)
{
    float y = 1.0f - UV.y;
    float x = abs(UV.x - 0.5f) * 2.0f;
    float n = SG_GradientNoise(float2(UV.x * 3.0f, y * 16.0f - Time * 13.0f), 1.0f) * 0.6f
        + SG_GradientNoise(float2(UV.x * 7.0f + 3.0f, y * 40.0f - Time * 27.0f), 1.0f) * 0.4f;
    float width = max(Width, 0.001f) * (0.82f + 0.12f * sin(Time * 43.0f));
    float reach = smoothstep(Open, Open - 0.03f, y) * smoothstep(0.0f, 0.012f, y);
    float edge = width * (0.42f + 0.42f * n);
    Core = smoothstep(edge * 0.75f, edge * 0.25f, x) * reach;
    Outer = (smoothstep(edge * 1.35f, edge * 0.55f, x) * (0.5f + 0.9f * n) + 0.5f * exp(-x / max(width * 0.32f, 0.001f)))
        * reach * smoothstep(1.0f, 0.8f, x) * step(0.02f, Width);
}

// ===== アニメ調 =====

/// @brief 画面の外から中心へ向かう集中線
void SpeedLines_float(float2 UV, float Time, float Inner, out float Alpha)
{
    float2 p = (UV - 0.5f) * 2.0f;
    float r = length(p);
    float turn = (atan2(p.y, p.x) / kGalTau + 0.5f) * 72.0f;
    float index = floor(turn);
    float random = SG_Hash21(float2(index, floor(Time * 16.0f)));
    float start = lerp(Inner, 1.0f, random);
    float width = saturate((r - start) * 1.6f) * 0.75f;
    Alpha = step(abs(frac(turn) - 0.5f) * 2.0f, width) * step(0.35f, random) * smoothstep(1.0f, 0.92f, r);
}

#endif
