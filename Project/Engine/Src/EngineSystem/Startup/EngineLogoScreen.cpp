#include "pch.h"
#include "EngineLogoScreen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <d2d1effects.h>
#include <format>
#include <initializer_list>
#include <iterator>
#include <numbers>
#include <span>
#include <utility>

#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dxguid.lib")

namespace CoreEngine
{
    namespace
    {
        using D2D1::ColorF;
        using D2D1::Matrix3x2F;
        using D2D1::Point2F;
        using D2D1::RectF;
        using Microsoft::WRL::ComPtr;

        constexpr float kPi = std::numbers::pi_v<float>;

        // ── 論理座標（1920×1080。水面の線は画面の中央） ──
        constexpr float kDesignWidth = 1920.0f;
        constexpr float kDesignHeight = 1080.0f;
        constexpr float kWaterY = kDesignHeight * 0.5f;

        // ── ロゴの寸法（輪は 120×120 の座標で持ち、kMarkScale 倍して置く） ──
        constexpr float kMarkHeight = 200.0f;
        constexpr float kMarkScale = kMarkHeight / 96.0f;
        constexpr float kMarkWidth = 112.0f * kMarkScale;
        constexpr float kMarkCenter = 60.0f;
        constexpr float kMarkShiftX = 5.0f;
        constexpr float kMarkOriginX = 4.0f;     // 置く位置に合わせる x
        constexpr float kWaterLineLeft = 6.0f;   // 輪の下の水面の線の両端
        constexpr float kWaterLineRight = 114.0f;
        constexpr float kRingOuter = 44.0f;
        constexpr float kRingInner = 28.0f;
        constexpr float kRingHalfWidth = (kRingOuter - kRingInner) * 0.5f;
        constexpr float kRingGapRadians = 40.0f * kPi / 180.0f;
        constexpr float kWordGap = 56.0f;
        constexpr float kFontSize = 72.0f;
        constexpr float kCapHeight = 54.0f;
        constexpr float kBaseline = kWaterY + kCapHeight * 0.5f;
        constexpr float kLetterSpacing = 0.14f * kFontSize;
        constexpr float kLetterSplitY = 0.062f * kCapHeight;
        constexpr float kLetterSplitX = 0.045f * kFontSize;
        constexpr float kWaterLineWidth = 1.2f * kMarkScale;
        constexpr wchar_t kWord[] = L"COREENGINE";

        /// @brief 輪の上と下のずれ（組み上がったとき。輪の座標）
        constexpr D2D1_POINT_2F kMarkTopShift{ -3.5f, -1.6f };
        constexpr D2D1_POINT_2F kMarkBlueShift{ 0.0f, 1.6f };
        constexpr D2D1_POINT_2F kMarkCyanShift{ 7.0f, 1.6f };

        // ── 色 ──
        constexpr UINT32 kBackCenterColor = 0x111B26;
        constexpr UINT32 kBackMiddleColor = 0x0B1118;
        constexpr UINT32 kBackEdgeColor = 0x06090E;
        constexpr UINT32 kFoamColor = 0xF2F5F7;
        constexpr UINT32 kLagoonColor = 0x6FD3E0;
        constexpr UINT32 kPrismColor = 0x5B7CFF;
        constexpr UINT32 kSparkColor = 0xA2E8FF;
        constexpr UINT32 kWhiteColor = 0xFFFFFF;

        // ── 時間の流れ（秒） ──
        constexpr float kDropStart = 0.2f;     // 雫が現れる
        constexpr float kImpact = 0.75f;       // 雫が水面に着く
        constexpr float kRippleSeconds = 2.6f; // 波紋 1 つの長さ
        constexpr float kSplitStart = 2.8f;    // 輪が 2 色に分かれ始める
        constexpr float kSplitEnd = 3.45f;
        constexpr float kLineStart = 2.6f;     // 輪の下の水面の線が伸び始める
        constexpr float kWordStart = 2.95f;    // 波の山が文字の上を走る
        constexpr float kWordEnd = 3.95f;
        constexpr float kSettled = 5.45f;      // ロゴが動かなくなる

        // 組み上がった後に落ち続ける雫
        constexpr float kIdleFirst = 5.6f;
        constexpr float kIdleInterval = 4.6f;
        constexpr float kIdleFall = 0.55f;

        // ── 波紋 ──
        constexpr float kRippleRatio = 0.11f;  // 寝ている輪の縦横比
        constexpr float kRippleStart = 20.0f;
        constexpr float kRippleReach = 1300.0f;
        constexpr float kRippleDelay = 0.16f;
        constexpr int32_t kRippleCount = 3;
        constexpr float kDropHeight = 440.0f;

        // ── 映り込み ──
        constexpr float kReflectionMargin = 20.0f;
        constexpr float kReflectionHeight = 40.0f;
        constexpr float kReflectionWave = 6.0f;

        // ── ぼかした光（縮めた絵で作る） ──
        constexpr float kGlowScale = 0.25f;
        constexpr float kGlowRadius = 20.0f;
        constexpr float kGlowStrength = 0.22f;

        // ── メーター ──
        constexpr float kMeterFromBottom = 152.0f;
        constexpr float kMeterTrackWidth = 2.0f;
        constexpr float kMeterFillWidth = 3.0f;
        constexpr float kMeterLabelSize = 17.0f;
        constexpr float kMeterLabelRaise = 22.0f;
        constexpr float kCreditSize = 15.0f;
        constexpr float kCreditMarginX = 48.0f;
        constexpr float kCreditMarginY = 40.0f;

        constexpr UINT32 kGrainSize = 256;

        float Clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }

        /// @brief 区間 [begin, end] のどこにいるか（0〜1）
        float Ramp(float time, float begin, float end) { return Clamp01((time - begin) / (end - begin)); }

        float Lerp(float a, float b, float t) { return a + (b - a) * t; }

        D2D1_POINT_2F Scaled(D2D1_POINT_2F point, float scale) { return { point.x * scale, point.y * scale }; }

        float EaseInQuad(float x) { return x * x; }

        float EaseOutCubic(float x)
        {
            const float rest = 1.0f - x;
            return 1.0f - rest * rest * rest;
        }

        float EaseInOutCubic(float x)
        {
            const float rest = 2.0f - 2.0f * x;
            return x < 0.5f ? 4.0f * x * x * x : 1.0f - rest * rest * rest * 0.5f;
        }

        /// @brief EaseInOutCubic が y になる x
        float InverseEaseInOutCubic(float y)
        {
            y = Clamp01(y);
            return y < 0.5f ? std::cbrt(y * 0.25f) : 1.0f - std::cbrt(2.0f * (1.0f - y)) * 0.5f;
        }

        float Smooth(float x) { return x * x * (3.0f - 2.0f * x); }

        D2D1_COLOR_F Color(UINT32 rgb, float alpha = 1.0f) { return ColorF(rgb, alpha); }

        D2D1_COLOR_F MixColor(UINT32 from, UINT32 to, float t)
        {
            const D2D1_COLOR_F a = Color(from);
            const D2D1_COLOR_F b = Color(to);
            return { Lerp(a.r, b.r, t), Lerp(a.g, b.g, t), Lerp(a.b, b.b, t), 1.0f };
        }

        /// @brief 時刻 age の波紋の横の半径
        float RippleRadius(float age) { return kRippleStart + kRippleReach * EaseOutCubic(Clamp01(age / kRippleSeconds)); }

        /// @brief 組み上がった後に落ちる雫のうち、time に見えている物が水面に着く時刻（まだ無ければ負）
        float IdleImpact(float time, float loadingTime)
        {
            const float count = std::floor(((std::min)(time, loadingTime) - kIdleFirst + kIdleFall) / kIdleInterval);
            return count < 0.0f ? -1.0f : kIdleFirst + kIdleInterval * count;
        }

        /// @brief 半径の並びの円を 1 つの形にする（重なりは 1 つおきに抜ける）
        ComPtr<ID2D1PathGeometry> CreateRings(ID2D1Factory1* factory, std::span<const float> radii)
        {
            ComPtr<ID2D1PathGeometry> geometry;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory->CreatePathGeometry(geometry.GetAddressOf())) || FAILED(geometry->Open(&sink))) {
                return nullptr;
            }
            sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
            for (const float radius : radii) {
                const D2D1_SIZE_F size{ radius, radius };
                sink->BeginFigure(Point2F(radius, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddArc(D2D1::ArcSegment(Point2F(-radius, 0.0f), size, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->AddArc(D2D1::ArcSegment(Point2F(radius, 0.0f), size, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            }
            return SUCCEEDED(sink->Close()) ? geometry : nullptr;
        }

        /// @brief 原点から見て、右の gap ラジアンずつを除いた扇形
        ComPtr<ID2D1PathGeometry> CreateRingOpening(ID2D1Factory1* factory, float gap)
        {
            constexpr float kRadius = 90.0f;
            ComPtr<ID2D1PathGeometry> geometry;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory->CreatePathGeometry(geometry.GetAddressOf())) || FAILED(geometry->Open(&sink))) {
                return nullptr;
            }
            const float x = kRadius * std::cos(gap);
            const float y = kRadius * std::sin(gap);
            sink->BeginFigure(Point2F(0.0f, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(Point2F(x, y));
            sink->AddArc(D2D1::ArcSegment(Point2F(x, -y), { kRadius, kRadius }, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            return SUCCEEDED(sink->Close()) ? geometry : nullptr;
        }

        /// @brief geometry のうち rect の内側だけの形
        ComPtr<ID2D1Geometry> CropGeometry(ID2D1Factory1* factory, ID2D1Geometry* geometry, const D2D1_RECT_F& rect)
        {
            ComPtr<ID2D1RectangleGeometry> area;
            ComPtr<ID2D1PathGeometry> cropped;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(factory->CreateRectangleGeometry(rect, &area))
                || FAILED(factory->CreatePathGeometry(cropped.GetAddressOf()))
                || FAILED(cropped->Open(&sink))
                || FAILED(geometry->CombineWithGeometry(area.Get(), D2D1_COMBINE_MODE_INTERSECT, nullptr, sink.Get()))
                || FAILED(sink->Close())) {
                return nullptr;
            }
            return cropped;
        }

        /// @brief 字体のファイルを直接読む
        ComPtr<IDWriteFontFace> LoadFontFace(const std::filesystem::path& file)
        {
            ComPtr<IDWriteFactory> factory;
            ComPtr<IDWriteFontFile> fontFile;
            ComPtr<IDWriteFontFace> face;
            BOOL isSupported = FALSE;
            DWRITE_FONT_FILE_TYPE fileType{};
            DWRITE_FONT_FACE_TYPE faceType{};
            UINT32 faceCount = 0;
            if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory), &factory))
                || FAILED(factory->CreateFontFileReference(file.c_str(), nullptr, &fontFile))
                || FAILED(fontFile->Analyze(&isSupported, &fileType, &faceType, &faceCount)) || !isSupported
                || FAILED(factory->CreateFontFace(faceType, 1, fontFile.GetAddressOf(), 0, DWRITE_FONT_SIMULATIONS_NONE, &face))) {
                return nullptr;
            }
            return face;
        }

        /// @brief 1 行の文字を、字体の中の番号と送り幅にした物
        struct GlyphLine {
            std::vector<UINT16> indices;
            std::vector<float> advances;
            float width = 0.0f; ///< 最後の字の後ろの字間を除いた幅
        };

        GlyphLine ShapeLine(IDWriteFontFace* face, std::wstring_view text, float size, float spacing)
        {
            GlyphLine line;
            if (!face || text.empty()) {
                return line;
            }
            const std::vector<UINT32> codePoints(text.begin(), text.end());
            const auto count = static_cast<UINT32>(codePoints.size());
            std::vector<DWRITE_GLYPH_METRICS> metrics(count);
            DWRITE_FONT_METRICS font{};
            face->GetMetrics(&font);
            line.indices.resize(count);
            if (FAILED(face->GetGlyphIndices(codePoints.data(), count, line.indices.data()))
                || FAILED(face->GetDesignGlyphMetrics(line.indices.data(), count, metrics.data(), FALSE))) {
                return {};
            }
            for (const DWRITE_GLYPH_METRICS& metric : metrics) {
                line.advances.push_back(static_cast<float>(metric.advanceWidth) * size / font.designUnitsPerEm + spacing);
                line.width += line.advances.back();
            }
            line.width -= spacing;
            return line;
        }

        ComPtr<ID2D1GradientStopCollection> CreateStops(ID2D1DeviceContext* context, std::initializer_list<D2D1_GRADIENT_STOP> stops)
        {
            ComPtr<ID2D1GradientStopCollection> collection;
            context->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &collection);
            return collection;
        }

        /// @brief 原点を中心にした半径 1 の円のグラデーション
        ComPtr<ID2D1RadialGradientBrush> CreateRadialBrush(ID2D1DeviceContext* context, std::initializer_list<D2D1_GRADIENT_STOP> stops)
        {
            ComPtr<ID2D1RadialGradientBrush> brush;
            if (const auto collection = CreateStops(context, stops)) {
                context->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(Point2F(), Point2F(), 1.0f, 1.0f),
                    collection.Get(), &brush);
            }
            return brush;
        }

        /// @brief start から end へ向かうグラデーション
        ComPtr<ID2D1LinearGradientBrush> CreateLinearBrush(ID2D1DeviceContext* context, D2D1_POINT_2F start, D2D1_POINT_2F end,
                                                           std::initializer_list<D2D1_GRADIENT_STOP> stops)
        {
            ComPtr<ID2D1LinearGradientBrush> brush;
            if (const auto collection = CreateStops(context, stops)) {
                context->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(start, end), collection.Get(), &brush);
            }
            return brush;
        }

        /// @brief 白と黒の薄い粒を敷き詰めるブラシ
        ComPtr<ID2D1BitmapBrush1> CreateGrainBrush(ID2D1DeviceContext* context)
        {
            constexpr UINT32 kMaxAlpha = 9;
            std::vector<UINT32> pixels(static_cast<size_t>(kGrainSize) * kGrainSize);
            UINT32 state = 0x9E3779B9u;
            for (UINT32& pixel : pixels) {
                state ^= state << 13;
                state ^= state >> 17;
                state ^= state << 5;
                const UINT32 alpha = (state >> 8) % (kMaxAlpha + 1);
                pixel = (alpha << 24) | ((state & 1u) ? alpha * 0x010101u : 0u);
            }
            ComPtr<ID2D1Bitmap1> bitmap;
            ComPtr<ID2D1BitmapBrush1> brush;
            const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (SUCCEEDED(context->CreateBitmap(D2D1::SizeU(kGrainSize, kGrainSize), pixels.data(), kGrainSize * sizeof(UINT32), &properties, &bitmap))) {
                context->CreateBitmapBrush(bitmap.Get(),
                    D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR), &brush);
            }
            return brush;
        }
    }

    bool EngineLogoScreen::Initialize(HWND hwnd, uint32_t width, uint32_t height, const std::filesystem::path& fontFile, std::wstring credit)
    {
        if (!canvas_.Initialize(hwnd, width, height)) {
            return false;
        }
        context_ = canvas_.GetContext();
        credit_ = std::move(credit);
        SetUpView(width, height);
        CreateWord(fontFile);
        return CreateBrushes() && CreateMark() && CreateLayers();
    }

    void EngineLogoScreen::SetUpView(uint32_t width, uint32_t height)
    {
        width_ = width;
        height_ = height;
        scale_ = (std::min)(static_cast<float>(width) / kDesignWidth, static_cast<float>(height) / kDesignHeight);
        // 水面の線がちょうど画素の境目に来るように置く
        const float offsetX = (static_cast<float>(width) - kDesignWidth * scale_) * 0.5f;
        const float offsetY = std::round(static_cast<float>(height) * 0.5f) - kWaterY * scale_;
        view_ = Matrix3x2F::Scale(scale_, scale_) * Matrix3x2F::Translation(offsetX, offsetY);
        viewLeft_ = -offsetX / scale_;
        viewRight_ = (static_cast<float>(width) - offsetX) / scale_;
        viewTop_ = -offsetY / scale_;
        viewBottom_ = (static_cast<float>(height) - offsetY) / scale_;
    }

    float EngineLogoScreen::MarkX(float x) const
    {
        return markLeft_ + (x - kMarkOriginX) * kMarkScale;
    }

    bool EngineLogoScreen::CreateBrushes()
    {
        const auto light = [this](UINT32 color) {
            return CreateRadialBrush(context_, { { 0.0f, Color(color) }, { 0.18f, Color(color, 0.45f) }, { 1.0f, Color(color, 0.0f) } });
        };
        sparkLight_ = light(kSparkColor);
        whiteLight_ = light(kWhiteColor);
        background_ = CreateRadialBrush(context_, { { 0.0f, Color(kBackCenterColor) }, { 0.55f, Color(kBackMiddleColor) }, { 1.0f, Color(kBackEdgeColor) } });
        dropBrush_ = CreateLinearBrush(context_, Point2F(0.0f, 0.0f), Point2F(0.0f, 1.0f), { { 0.0f, Color(kSparkColor, 0.0f) }, { 1.0f, Color(kWhiteColor) } });
        meterBrush_ = CreateLinearBrush(context_, Point2F(0.0f, 0.0f), Point2F(1.0f, 0.0f),
            { { 0.0f, Color(kPrismColor) }, { 0.55f, Color(kLagoonColor) }, { 1.0f, Color(kFoamColor) } });
        grain_ = CreateGrainBrush(context_);

        const auto stroke = [this](D2D1_CAP_STYLE cap, ComPtr<ID2D1StrokeStyle>& style) {
            return SUCCEEDED(canvas_.GetFactory()->CreateStrokeStyle(
                D2D1::StrokeStyleProperties(cap, cap, cap, D2D1_LINE_JOIN_ROUND), nullptr, 0, style.GetAddressOf()));
        };
        return SUCCEEDED(context_->CreateSolidColorBrush(Color(kWhiteColor), &solid_))
            && stroke(D2D1_CAP_STYLE_FLAT, smoothStroke_) && stroke(D2D1_CAP_STYLE_ROUND, roundStroke_)
            && sparkLight_ && whiteLight_ && background_ && dropBrush_ && meterBrush_ && grain_;
    }

    bool EngineLogoScreen::CreateMark()
    {
        /// @brief C の輪の半分（外の弧の両端と、内の弧の両端）
        struct Half {
            D2D1_POINT_2F outerStart;
            D2D1_POINT_2F outerEnd;
            D2D1_SWEEP_DIRECTION outerSweep;
            D2D1_POINT_2F innerStart;
            D2D1_POINT_2F innerEnd;
            D2D1_SWEEP_DIRECTION innerSweep;
        };
        constexpr Half kTop{ { 93.71f, 31.72f }, { 16.0f, 60.0f }, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                             { 32.0f, 60.0f }, { 81.45f, 42.0f }, D2D1_SWEEP_DIRECTION_CLOCKWISE };
        constexpr Half kBottom{ { 16.0f, 60.0f }, { 93.71f, 88.28f }, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                { 81.45f, 78.0f }, { 32.0f, 60.0f }, D2D1_SWEEP_DIRECTION_CLOCKWISE };
        const auto create = [this](const Half& half, ComPtr<ID2D1PathGeometry>& geometry) {
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(canvas_.GetFactory()->CreatePathGeometry(geometry.GetAddressOf())) || FAILED(geometry->Open(&sink))) {
                return false;
            }
            sink->BeginFigure(half.outerStart, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddArc(D2D1::ArcSegment(half.outerEnd, { kRingOuter, kRingOuter }, 0.0f, half.outerSweep, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(half.innerStart);
            sink->AddArc(D2D1::ArcSegment(half.innerEnd, { kRingInner, kRingInner }, 0.0f, half.innerSweep, D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            return SUCCEEDED(sink->Close());
        };
        return create(kTop, markTop_) && create(kBottom, markBottom_);
    }

    void EngineLogoScreen::CreateWord(const std::filesystem::path& fontFile)
    {
        fontFace_ = LoadFontFace(fontFile);
        const GlyphLine line = ShapeLine(fontFace_.Get(), kWord, kFontSize, kLetterSpacing);

        // 輪と文字を合わせた幅で中央に置く
        markLeft_ = (kDesignWidth - (kMarkWidth + kWordGap + line.width)) * 0.5f;
        wordLeft_ = markLeft_ + kMarkWidth + kWordGap;
        wordRight_ = wordLeft_ + line.width;

        // 波の山が輪の右端から文字の先まで走り、通った文字から上がり始める
        const float waveStart = MarkX(kWaterLineRight);
        const float waveEnd = wordRight_ + 60.0f;
        constexpr float kFar = 1.0e4f;
        constexpr float kCutY = -kCapHeight * 0.5f;
        float x = wordLeft_;
        for (size_t i = 0; i < line.indices.size(); ++i) {
            ComPtr<ID2D1PathGeometry> outline;
            ComPtr<ID2D1GeometrySink> sink;
            ID2D1Factory1* factory = canvas_.GetFactory();
            Letter letter;
            letter.x = x;
            letter.width = line.advances[i] - kLetterSpacing;
            letter.riseTime = kWordStart - 0.05f
                + (kWordEnd - kWordStart) * InverseEaseInOutCubic((x + letter.width * 0.5f - waveStart) / (waveEnd - waveStart));
            x += line.advances[i];
            if (SUCCEEDED(factory->CreatePathGeometry(outline.GetAddressOf()))
                && SUCCEEDED(outline->Open(&sink))
                && SUCCEEDED(fontFace_->GetGlyphRunOutline(kFontSize, &line.indices[i], nullptr, nullptr, 1, FALSE, FALSE, sink.Get()))
                && SUCCEEDED(sink->Close())) {
                letter.top = CropGeometry(factory, outline.Get(), RectF(-kFar, -kFar, kFar, kCutY));
                letter.bottom = CropGeometry(factory, outline.Get(), RectF(-kFar, kCutY, kFar, kFar));
            }
            if (letter.top && letter.bottom) {
                letters_.push_back(std::move(letter));
            }
        }
    }

    bool EngineLogoScreen::CreateLayers()
    {
        const auto pixels = [](float value) { return static_cast<uint32_t>((std::max)(1.0f, std::ceil(value))); };
        const uint32_t glowWidth = pixels(static_cast<float>(width_) * kGlowScale);
        const uint32_t glowHeight = pixels(static_cast<float>(height_) * kGlowScale);
        glowSource_ = canvas_.CreateLayer(glowWidth, glowHeight);
        glow_ = canvas_.CreateLayer(glowWidth, glowHeight);

        // 映り込みは文字の下半分が入る大きさだけ持つ。左上は画素の境目に合わせる
        const D2D1_POINT_2F corner = view_.TransformPoint(Point2F(wordLeft_ - kReflectionMargin, kWaterY));
        reflectionOrigin_ = Point2F(std::floor(corner.x), std::round(corner.y));
        reflection_ = canvas_.CreateLayer(pixels((wordRight_ - wordLeft_ + kReflectionMargin * 2.0f) * scale_), pixels(kReflectionHeight * scale_));

        if (!glowSource_ || !glow_ || !reflection_ || FAILED(context_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_))) {
            return false;
        }
        blur_->SetInput(0, glowSource_.Get());
        return SUCCEEDED(blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, (std::max)(0.5f, kGlowRadius * scale_ * kGlowScale)));
    }

    bool EngineLogoScreen::Render(const Frame& frame)
    {
        const auto time = static_cast<float>(frame.time);
        canvas_.BeginDraw();
        if (frame.coverage < 1.0f || frame.brightness <= 0.0f) {
            context_->Clear(ColorF(0.0f, 0.0f, 0.0f, frame.coverage));
            return canvas_.EndDraw();
        }

        // 別の絵に描いておく物を先に作る
        const float idleImpact = IdleImpact(time, static_cast<float>(frame.loadingTime));
        const float idleAge = idleImpact < 0.0f ? -1.0f : time - idleImpact;
        float waveHeight = time < kWordStart ? 0.0f : kReflectionWave * std::exp(-(std::max)(0.0f, time - kWordEnd) * 2.2f);
        if (idleAge > 0.0f) {
            waveHeight = (std::max)(waveHeight, 3.2f * Smooth(Ramp(idleAge, 0.05f, 0.5f)) * std::exp(-idleAge * 1.3f));
        }
        const bool isWaving = waveHeight >= 0.05f;
        UpdateGlow(time);
        if (isWaving) {
            context_->SetTarget(reflection_.Get());
            context_->Clear(Color(0, 0.0f));
            DrawLetterBottoms(view_ * Matrix3x2F::Translation(-reflectionOrigin_.x, -reflectionOrigin_.y), time);
        }

        context_->SetTarget(canvas_.GetScreen());
        context_->Clear(ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        DrawBackground(time);

        const float tilt = EaseInOutCubic(Ramp(time, 1.2f, 2.1f));
        DrawFlatRings(time - kImpact, 0.5f, 0.3f, 1.0f - tilt);
        DrawFlatRings(idleAge, 0.42f, 0.24f, 1.0f);
        DrawLogo(view_, time);
        if (isWaving) {
            DrawReflection(time, waveHeight);
        } else {
            DrawLetterBottoms(view_, time);
        }
        DrawWaterLines(time);
        DrawLights(time, idleImpact);
        DrawMeter(time, frame.progress);
        DrawGrain(Smooth(Ramp(time, 0.0f, 0.5f)));

        if (frame.brightness < 1.0f) {
            context_->SetTransform(Matrix3x2F::Identity());
            solid_->SetColor(Color(0, 1.0f - frame.brightness));
            solid_->SetOpacity(1.0f);
            context_->FillRectangle(RectF(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_)), solid_.Get());
        }
        return canvas_.EndDraw();
    }

    void EngineLogoScreen::DrawBackground(float time)
    {
        constexpr float kRadius = kDesignWidth * 0.62f;
        context_->SetTransform(view_);
        background_->SetTransform(Matrix3x2F::Scale(kRadius, kRadius) * Matrix3x2F::Translation(kDesignWidth * 0.5f, kWaterY));
        background_->SetOpacity(Smooth(Ramp(time, 0.0f, 0.5f)));
        context_->FillRectangle(RectF(viewLeft_, viewTop_, viewRight_, viewBottom_), background_.Get());
    }

    void EngineLogoScreen::DrawFlatRings(float age, float mainOpacity, float subOpacity, float scale)
    {
        const float center = MarkX(kMarkCenter + kMarkShiftX);
        context_->SetTransform(view_);
        for (int32_t i = 0; i < kRippleCount; ++i) {
            const float ringAge = age - static_cast<float>(i) * kRippleDelay;
            if (ringAge <= 0.0f || ringAge >= kRippleSeconds) {
                continue;
            }
            const float radius = RippleRadius(ringAge);
            solid_->SetColor(Color(kLagoonColor));
            solid_->SetOpacity((i == 0 ? mainOpacity : subOpacity) * std::pow(1.0f - ringAge / kRippleSeconds, 1.6f) * scale);
            context_->DrawEllipse(D2D1::Ellipse(Point2F(center, kWaterY), radius, radius * kRippleRatio), solid_.Get(), 1.6f);
        }
    }

    void EngineLogoScreen::DrawLogo(const Matrix3x2F& view, float time)
    {
        if (time < kSplitStart) {
            DrawWaterRings(view, time);
        } else {
            DrawMark(view, time);
        }

        // 輪の中心から左右へ伸びる水面の線
        if (const float open = EaseOutCubic(Ramp(time, kLineStart, kLineStart + 0.3f)); open > 0.0f) {
            const float center = MarkX(kMarkCenter + kMarkShiftX);
            context_->SetTransform(view);
            solid_->SetColor(Color(kLagoonColor));
            solid_->SetOpacity(0.7f);
            context_->DrawLine(Point2F(Lerp(center, MarkX(kWaterLineLeft), open), kWaterY), Point2F(Lerp(center, MarkX(kWaterLineRight), open), kWaterY),
                solid_.Get(), kWaterLineWidth);
        }
        DrawLetterTops(view, time);
    }

    void EngineLogoScreen::DrawWaterRings(const Matrix3x2F& view, float time)
    {
        if (time <= kImpact) {
            return;
        }
        // 2 本の輪が広がって止まり、起き上がりながら太くなって 1 本につながる
        const float outer = kRingOuter * EaseOutCubic(Ramp(time, kImpact, kImpact + 1.15f));
        const float inner = kRingInner * EaseOutCubic(Ramp(time, kImpact + 0.12f, kImpact + 1.25f));
        const float width = Lerp(2.4f / kMarkScale, kRingHalfWidth, EaseInOutCubic(Ramp(time, 1.95f, 2.45f)));
        const float tilt = EaseInOutCubic(Ramp(time, 1.2f, 2.1f));
        std::vector<float> radii;
        if (outer > width + 0.05f) {
            radii.insert(radii.end(), { outer, outer - width });
        }
        if (inner > 0.5f) {
            radii.insert(radii.end(), { inner + width, inner });
        }
        const ComPtr<ID2D1PathGeometry> rings = CreateRings(canvas_.GetFactory(), radii);
        if (!rings) {
            return;
        }

        const Matrix3x2F standing = Matrix3x2F::Scale(kMarkScale, kMarkScale)
            * Matrix3x2F::Translation(MarkX(kMarkCenter + kMarkShiftX), kWaterY)
            * view;
        const Matrix3x2F lying = Matrix3x2F::Scale(1.0f, Lerp(kRippleRatio, 1.0f, tilt)) * standing;
        const D2D1_COLOR_F color = MixColor(kLagoonColor, kFoamColor, Smooth(Ramp(time, 1.6f, 2.4f)));
        const float opacity = Ramp(time, kImpact, kImpact + 0.15f);

        // 右側が開いて C になる
        const float gap = kRingGapRadians * EaseOutCubic(Ramp(time, 2.4f, 2.8f));
        const ComPtr<ID2D1PathGeometry> opening = gap > 0.0f ? CreateRingOpening(canvas_.GetFactory(), gap) : nullptr;
        if (opening) {
            context_->SetTransform(standing);
            context_->PushLayer(D2D1::LayerParameters1(RectF(-kRingOuter, -kRingOuter, kRingOuter, kRingOuter), opening.Get()), nullptr);
        }
        Fill(rings.Get(), lying, color, opacity);
        if (opening) {
            context_->PopLayer();
        }
    }

    void EngineLogoScreen::DrawMark(const Matrix3x2F& view, float time)
    {
        const float split = EaseInOutCubic(Ramp(time, kSplitStart, kSplitEnd));
        const float tint = Smooth(Ramp(time, kSplitStart, kSplitStart + 0.4f));
        const Matrix3x2F base = Matrix3x2F::Translation(kMarkShiftX, 0.0f) * Matrix3x2F::Scale(kMarkScale, kMarkScale)
            * Matrix3x2F::Translation(MarkX(0.0f), kWaterY - kMarkCenter * kMarkScale)
            * view;
        const D2D1_POINT_2F top = Scaled(kMarkTopShift, split);
        const D2D1_POINT_2F blue = Scaled(kMarkBlueShift, split);
        const D2D1_POINT_2F cyan = Scaled(kMarkCyanShift, split);
        Fill(markTop_.Get(), Matrix3x2F::Translation(top.x, top.y) * base, Color(kFoamColor));
        Fill(markBottom_.Get(), Matrix3x2F::Translation(blue.x, blue.y) * base, MixColor(kFoamColor, kPrismColor, tint));
        Fill(markBottom_.Get(), Matrix3x2F::Translation(cyan.x, cyan.y) * base, MixColor(kFoamColor, kLagoonColor, tint));
        FillInside(markBottom_.Get(), blue, markBottom_.Get(), cyan, base, MixColor(kFoamColor, kSparkColor, tint), 1.0f);
    }

    void EngineLogoScreen::DrawLetterTops(const Matrix3x2F& view, float time)
    {
        // 水面より下にある分は隠す
        context_->SetTransform(view);
        context_->PushAxisAlignedClip(RectF(viewLeft_, viewTop_, viewRight_, kWaterY), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (const Letter& letter : letters_) {
            const float opacity = Smooth(Ramp(time, letter.riseTime, letter.riseTime + 0.45f));
            if (opacity <= 0.0f) {
                continue;
            }
            const float rise = EaseOutCubic(Ramp(time, letter.riseTime, letter.riseTime + 0.8f));
            const float split = EaseInOutCubic(Ramp(time, letter.riseTime + 0.6f, letter.riseTime + 1.4f));
            Fill(letter.top.Get(),
                Matrix3x2F::Translation(letter.x - kLetterSplitX * 0.5f * split, kBaseline + Lerp(kCapHeight * 0.3f, -kLetterSplitY, rise))
                    * view,
                Color(kFoamColor), opacity);
        }
        context_->PopAxisAlignedClip();
    }

    void EngineLogoScreen::DrawLetterBottoms(const Matrix3x2F& view, float time)
    {
        for (const Letter& letter : letters_) {
            const float opacity = Smooth(Ramp(time, letter.riseTime, letter.riseTime + 0.45f));
            if (opacity <= 0.0f) {
                continue;
            }
            const float split = EaseInOutCubic(Ramp(time, letter.riseTime + 0.6f, letter.riseTime + 1.4f));
            const Matrix3x2F base = Matrix3x2F::Translation(letter.x, kBaseline) * view;
            const D2D1_POINT_2F blue = Point2F(0.0f, kLetterSplitY);
            const D2D1_POINT_2F cyan = Point2F(kLetterSplitX * split, kLetterSplitY);
            Fill(letter.bottom.Get(), Matrix3x2F::Translation(blue.x, blue.y) * base, Color(kPrismColor), opacity);
            Fill(letter.bottom.Get(), Matrix3x2F::Translation(cyan.x, cyan.y) * base, Color(kLagoonColor), opacity);
            FillInside(letter.bottom.Get(), blue, letter.bottom.Get(), cyan, base, Color(kSparkColor), opacity * opacity);
        }
    }

    void EngineLogoScreen::DrawReflection(float time, float waveHeight)
    {
        // 細い帯に分け、帯ごとに横へずらして水面の揺れにする
        const D2D1_SIZE_F size = reflection_->GetSize();
        const float step = (std::max)(1.0f, std::round(2.0f * scale_));
        context_->SetTransform(Matrix3x2F::Identity());
        context_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        for (float top = 0.0f; top < size.height; top += step) {
            const float bottom = (std::min)(size.height, top + step);
            const float depth = (top + bottom) * 0.5f / scale_;
            const float shift = waveHeight * std::sin(depth * 0.13f - time * 8.5f) * (std::min)(1.0f, 0.3f + depth / 40.0f) * scale_;
            const D2D1_RECT_F source = RectF(0.0f, top, size.width, bottom);
            const D2D1_RECT_F destination = RectF(reflectionOrigin_.x + shift, reflectionOrigin_.y + top,
                reflectionOrigin_.x + shift + size.width, reflectionOrigin_.y + bottom);
            context_->DrawBitmap(reflection_.Get(), &destination, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &source);
        }
        context_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }

    void EngineLogoScreen::DrawWaterLines(float time)
    {
        context_->SetTransform(view_);
        const float center = MarkX(kMarkCenter + kMarkShiftX);

        // 雫が着いた所から左右へ伝わる波
        const float age = time - kImpact;
        if (const float opacity = 0.6f * (1.0f - Smooth(Ramp(time, 1.1f, 1.75f))); age > 0.0f && opacity > 0.0f) {
            constexpr float kFade = 70.0f;
            const float front = RippleRadius(age);
            const float height = 8.0f * std::exp(-age * 1.7f);
            const float left = (std::max)(viewLeft_, center - front);
            const float right = (std::min)(viewRight_, center + front);
            const float fade = (std::min)(0.45f, kFade / (right - left));
            if (const auto brush = CreateLinearBrush(context_, Point2F(left, 0.0f), Point2F(right, 0.0f),
                    { { 0.0f, Color(kLagoonColor, 0.0f) }, { fade, Color(kLagoonColor) }, { 1.0f - fade, Color(kLagoonColor) }, { 1.0f, Color(kLagoonColor, 0.0f) } })) {
                brush->SetOpacity(opacity);
                DrawCurve(left, right, [&](float x) {
                    const float distance = std::abs(x - center);
                    return kWaterY + height * std::sin((x - center) / 32.0f - age * 10.0f) * std::exp(-distance / 650.0f)
                        * Smooth(Clamp01((front - distance) / 80.0f));
                }, brush.Get(), kWaterLineWidth, smoothStroke_.Get());
            }
        }

        // 輪の右端から文字の先まで走る波の山
        const float run = Ramp(time, kWordStart, kWordEnd);
        if (const float opacity = 0.7f * (1.0f - Smooth(Ramp(time, kWordEnd - 0.1f, kWordEnd + 0.5f))); run > 0.0f && opacity > 0.0f) {
            const float left = MarkX(kWaterLineRight);
            const float head = Lerp(left, wordRight_ + 60.0f, EaseInOutCubic(run));
            solid_->SetColor(Color(kLagoonColor));
            solid_->SetOpacity(opacity);
            DrawCurve(left, head, [&](float x) {
                const float distance = (x - head) / 70.0f;
                return kWaterY + 7.0f * std::sin((x - head) / 15.0f) * std::exp(-distance * distance) * (std::min)(1.0f, run * 6.0f);
            }, solid_.Get(), kWaterLineWidth, smoothStroke_.Get());
        }
    }

    void EngineLogoScreen::DrawLights(float time, float idleImpact)
    {
        const float center = MarkX(kMarkCenter + kMarkShiftX);
        context_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);

        // ロゴのまわりのにじみ
        const float strength = kGlowStrength + 0.25f * std::sin(kPi * Ramp(time, 0.9f, 2.6f));
        const D2D1_RECT_F screen = RectF(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_));
        context_->SetTransform(Matrix3x2F::Identity());
        context_->DrawBitmap(glow_.Get(), &screen, strength, D2D1_INTERPOLATION_MODE_LINEAR);

        context_->SetTransform(view_);
        // 雫と、水面に着いた光
        DrawDrop(time, kDropStart, kImpact);
        if (time >= kImpact) {
            DrawSpot(sparkLight_.Get(), center, kWaterY, 150.0f, 0.75f * std::exp(-(time - kImpact) * 7.0f));
        }
        if (idleImpact >= 0.0f) {
            DrawDrop(time, idleImpact - kIdleFall, idleImpact);
            if (time >= idleImpact) {
                DrawSpot(sparkLight_.Get(), center, kWaterY, 110.0f, 0.5f * std::exp(-(time - idleImpact) * 7.0f));
            }
        }

        // C が開く所
        DrawSpot(sparkLight_.Get(), MarkX(96.0f + kMarkShiftX), kWaterY, 64.0f, 0.8f * std::sin(kPi * Ramp(time, 2.4f, 2.85f)));

        // 水面の線が伸びるときのひらめき
        if (const float open = EaseOutCubic(Ramp(time, kLineStart, kLineStart + 0.3f)); open > 0.0f) {
            solid_->SetColor(Color(kWhiteColor));
            solid_->SetOpacity(0.9f * std::exp(-(time - kLineStart) * 5.0f));
            context_->DrawLine(Point2F(Lerp(center, MarkX(kWaterLineLeft), open), kWaterY), Point2F(Lerp(center, MarkX(kWaterLineRight), open), kWaterY),
                solid_.Get(), kWaterLineWidth * 2.0f);
        }

        // 文字の上を走る波の先
        const float run = Ramp(time, kWordStart, kWordEnd);
        DrawSpot(sparkLight_.Get(), Lerp(MarkX(kWaterLineRight), wordRight_ + 60.0f, EaseInOutCubic(run)), kWaterY, 44.0f, 0.8f * std::sin(kPi * run));

        context_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }

    void EngineLogoScreen::DrawMeter(float time, float progress)
    {
        const float opacity = Smooth(Ramp(time, 0.35f, 0.95f));
        if (opacity <= 0.0f) {
            return;
        }
        const float left = MarkX(kMarkCenter + kMarkShiftX - kRingOuter);
        const float right = wordRight_;
        const float baseY = viewBottom_ - kMeterFromBottom;
        const float head = Lerp(left, right, progress);
        // 両端では波を消す
        const float presence = (std::min)(1.0f, progress * 12.0f) * (std::min)(1.0f, (1.0f - progress) * 12.0f);
        const auto heightAt = [&](float x) {
            const float distance = x - head;
            return baseY + 4.2f * std::sin(distance / 11.0f - time * 5.0f) * std::exp(-(distance / 46.0f) * (distance / 46.0f)) * presence;
        };

        context_->SetTransform(view_);
        solid_->SetColor(Color(kLagoonColor));
        solid_->SetOpacity(0.2f * opacity);
        DrawCurve(left, right, heightAt, solid_.Get(), kMeterTrackWidth, smoothStroke_.Get());
        if (head - left > 1.0f) {
            meterBrush_->SetTransform(Matrix3x2F::Scale(head - left, 1.0f) * Matrix3x2F::Translation(left, 0.0f));
            meterBrush_->SetOpacity(opacity);
            DrawCurve(left, head, heightAt, meterBrush_.Get(), kMeterFillWidth, roundStroke_.Get());
            context_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
            DrawSpot(sparkLight_.Get(), head, heightAt(head), 24.0f, 0.5f * opacity * presence);
            context_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        }

        const float labelY = baseY - kMeterLabelRaise;
        DrawLabel(L"LOADING", left, labelY, kMeterLabelSize, 0.14f * kMeterLabelSize, Color(kFoamColor), 0.62f * opacity, false);
        DrawLabel(std::format(L"{}%", static_cast<int32_t>(progress * 100.0f + 0.5f)), right, labelY, kMeterLabelSize, 0.0f, Color(kFoamColor), opacity, true);
        if (!credit_.empty()) {
            DrawLabel(credit_, viewRight_ - kCreditMarginX, viewBottom_ - kCreditMarginY, kCreditSize, 0.08f * kCreditSize, Color(kFoamColor), 0.7f * opacity, true);
        }
    }

    void EngineLogoScreen::DrawGrain(float opacity)
    {
        context_->SetTransform(Matrix3x2F::Identity());
        grain_->SetOpacity(opacity);
        context_->FillRectangle(RectF(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_)), grain_.Get());
    }

    void EngineLogoScreen::UpdateGlow(float time)
    {
        if (isGlowSettled_) {
            return;
        }
        isGlowSettled_ = time > kSettled;
        context_->SetTarget(glowSource_.Get());
        context_->Clear(Color(0, 0.0f));
        DrawLogo(view_ * Matrix3x2F::Scale(kGlowScale, kGlowScale), time);
        context_->SetTarget(glow_.Get());
        context_->SetTransform(Matrix3x2F::Identity());
        context_->Clear(Color(0, 0.0f));
        context_->DrawImage(blur_.Get());
    }

    void EngineLogoScreen::Fill(ID2D1Geometry* geometry, const Matrix3x2F& transform, D2D1_COLOR_F color, float opacity)
    {
        context_->SetTransform(transform);
        solid_->SetColor(color);
        solid_->SetOpacity(opacity);
        context_->FillGeometry(geometry, solid_.Get());
    }

    void EngineLogoScreen::FillInside(ID2D1Geometry* clip, D2D1_POINT_2F clipOffset, ID2D1Geometry* geometry, D2D1_POINT_2F offset,
                                      const Matrix3x2F& transform, D2D1_COLOR_F color, float opacity)
    {
        const Matrix3x2F clipTransform = Matrix3x2F::Translation(clipOffset.x, clipOffset.y);
        D2D1_RECT_F bounds{};
        if (FAILED(clip->GetBounds(clipTransform, &bounds))) {
            return;
        }
        context_->SetTransform(transform);
        context_->PushLayer(D2D1::LayerParameters1(bounds, clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, clipTransform), nullptr);
        Fill(geometry, Matrix3x2F::Translation(offset.x, offset.y) * transform, color, opacity);
        context_->PopLayer();
    }

    void EngineLogoScreen::DrawSpot(ID2D1Brush* light, float x, float y, float radius, float opacity)
    {
        if (opacity <= 0.0f) {
            return;
        }
        light->SetTransform(Matrix3x2F::Scale(radius, radius) * Matrix3x2F::Translation(x, y));
        light->SetOpacity((std::min)(1.0f, opacity));
        context_->FillRectangle(RectF(x - radius, y - radius, x + radius, y + radius), light);
    }

    void EngineLogoScreen::DrawDrop(float time, float start, float hit)
    {
        if (time < start || time >= hit) {
            return;
        }
        constexpr float kWidth = 3.0f;
        const float fall = EaseInQuad(Ramp(time, start, hit));
        const float x = MarkX(kMarkCenter + kMarkShiftX);
        const float y = kWaterY - kDropHeight * (1.0f - fall);
        const float length = 24.0f + 90.0f * fall;
        const float opacity = Ramp(time, start, start + 0.12f);
        dropBrush_->SetTransform(Matrix3x2F::Scale(1.0f, length) * Matrix3x2F::Translation(0.0f, y - length));
        dropBrush_->SetOpacity(opacity);
        context_->DrawLine(Point2F(x, y - length), Point2F(x, y), dropBrush_.Get(), kWidth, roundStroke_.Get());
        DrawSpot(whiteLight_.Get(), x, y, 8.0f + 6.0f * kWidth, opacity);
    }

    template <class HeightAt>
    void EngineLogoScreen::DrawCurve(float left, float right, HeightAt&& heightAt, ID2D1Brush* brush, float width, ID2D1StrokeStyle* style)
    {
        constexpr float kStep = 3.0f;
        ComPtr<ID2D1PathGeometry> geometry;
        ComPtr<ID2D1GeometrySink> sink;
        if (right - left <= 1.0f
            || FAILED(canvas_.GetFactory()->CreatePathGeometry(geometry.GetAddressOf())) || FAILED(geometry->Open(&sink))) {
            return;
        }
        std::vector<D2D1_POINT_2F> points;
        points.reserve(static_cast<size_t>((right - left) / kStep) + 2);
        for (float x = left + kStep; x < right; x += kStep) {
            points.push_back(Point2F(x, heightAt(x)));
        }
        points.push_back(Point2F(right, heightAt(right)));
        sink->BeginFigure(Point2F(left, heightAt(left)), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLines(points.data(), static_cast<UINT32>(points.size()));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
            context_->DrawGeometry(geometry.Get(), brush, width, style);
        }
    }

    void EngineLogoScreen::DrawLabel(std::wstring_view text, float left, float baseline, float size, float spacing, D2D1_COLOR_F color, float opacity,
                                     bool alignRight)
    {
        const GlyphLine line = ShapeLine(fontFace_.Get(), text, size, spacing);
        if (line.indices.empty()) {
            return;
        }
        DWRITE_GLYPH_RUN run{};
        run.fontFace = fontFace_.Get();
        run.fontEmSize = size;
        run.glyphCount = static_cast<UINT32>(line.indices.size());
        run.glyphIndices = line.indices.data();
        run.glyphAdvances = line.advances.data();
        solid_->SetColor(color);
        solid_->SetOpacity(opacity);
        context_->SetTransform(view_);
        context_->DrawGlyphRun(Point2F(alignRight ? left - line.width : left, baseline), &run, solid_.Get(), DWRITE_MEASURING_MODE_NATURAL);
    }
}
