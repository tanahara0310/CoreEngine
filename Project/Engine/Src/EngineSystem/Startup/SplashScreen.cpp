#include "pch.h"
#include "SplashScreen.h"

#include "EngineSystem/EngineVersion.h"
#include "EngineSystem/Settings/ProjectSettings.h"
#include "Graphics/Upscaling/Dlss/DlssUpscaler.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/String/Utf8.h"
#include "WinApp/WinApp.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <numbers>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace CoreEngine
{
    namespace
    {
        constexpr const wchar_t* kSplashClassName = L"CoreEngineSplashClass";
        constexpr const wchar_t* kEngineName = L"CoreEngine";

        // 96 DPI 基準の論理サイズ。実 DPI に合わせて拡大する
        constexpr int32_t kBaseWidth = 768;
        constexpr int32_t kBaseHeight = 432;

        // 描き直す間隔（ミリ秒）
        constexpr DWORD kFrameIntervalMs = 33;

        // この秒数以上かかったステップと工程は金色にする
        constexpr double kSlowSeconds = 1.0;

        // 今の工程で開いて見せるステップの数
        constexpr int32_t kOpenStepCount = 8;

        constexpr const wchar_t* kUiFace = L"Yu Gothic UI";
        constexpr const wchar_t* kMonoFace = L"Consolas";
        constexpr const wchar_t* kSymbolFace = L"Segoe UI Symbol";
        constexpr const wchar_t* kNumberFace = L"Bahnschrift";
        constexpr const wchar_t* kLogoFace = L"Michroma";

        /// @brief 書き出したゲームの画面で選べる字体（先頭が既定）
        constexpr SplashScreen::Font kGameFonts[] = {
            { "ZenKakuGothicNew", "Zen Kaku Gothic New（既定）",
              { "ZenKakuGothicNew-Medium.ttf", "ZenKakuGothicNew-Bold.ttf", nullptr },
              L"Zen Kaku Gothic New Medium", FW_MEDIUM, L"Zen Kaku Gothic New", FW_BOLD, nullptr, 400, 0, 1 },
            { "NotoSansJP", "Noto Sans JP",
              { "NotoSansJP-VF.ttf", nullptr, nullptr },
              L"Noto Sans JP", FW_NORMAL, L"Noto Sans JP", FW_BOLD, nullptr, 380, 0, 2 },
            { "ShipporiMinchoB1", "しっぽり明朝 B1",
              { "ShipporiMinchoB1-Medium.ttf", "ShipporiMinchoB1-Bold.ttf", nullptr },
              L"Shippori Mincho B1 Medium", FW_MEDIUM, L"Shippori Mincho B1", FW_BOLD, nullptr, 400, 0, 3 },
            { "Michroma", "Michroma ＋ Zen Kaku Gothic New",
              { "ZenKakuGothicNew-Medium.ttf", "ZenKakuGothicNew-Bold.ttf", "Michroma-Regular.ttf" },
              L"Zen Kaku Gothic New Medium", FW_MEDIUM, L"Zen Kaku Gothic New", FW_BOLD, kLogoFace, 400, 300, 2 },
        };

        // 字体のファイルを読めなかったときの題名の字の間（96 DPI 基準）
        constexpr int32_t kFallbackTitleSpacing = 6;

        /// @brief フォントの番号（fonts_ の並び）
        enum FontId : size_t {
            kFontStripTitle,
            kFontStripSmall,
            kFontStripPhase,
            kFontStripVersion,
            kFontHeader,
            kFontHeaderCount,
            kFontNote,
            kFontNoteBold,
            kFontIcon,
            kFontMark,
            kFontPhaseRow,
            kFontPhaseRowBold,
            kFontStepRow,
            kFontMeta,
            kFontTime,
            kFontDetail,
            kFontPercent,
            kFontFooter,
            kFontGameTitle,
            kFontGameSubtitle,
            kFontGameStage,
            kFontGameStageBold,
            kFontGamePercent,
            kFontGameNote,
            kFontGameTipLabel,
            kFontGameTip,
            kFontCount,
        };

        // ── エディタ：左の画像の帯（96 DPI 基準） ──
        constexpr int32_t kStripWidth = 260;
        constexpr int32_t kStripImageOffset = 360;
        constexpr int32_t kStripLeft = 18;
        constexpr int32_t kLogoTop = 350;
        constexpr int32_t kLogoHeight = 38;

        // ── エディタ：右の起動ログ（96 DPI 基準） ──
        constexpr int32_t kPanelLeft = 276;
        constexpr int32_t kPanelRight = 752;
        constexpr int32_t kBoxTop = 38;
        constexpr int32_t kBoxBottom = 71;
        constexpr int32_t kRowTop = 82;
        constexpr int32_t kRowHeight = 15;
        constexpr int32_t kRowPitch = 17;
        constexpr int32_t kTimeWidth = 58;
        constexpr int32_t kBarTop = 384;
        constexpr int32_t kBarHeight = 4;

        constexpr COLORREF kPanelColor = RGB(10, 15, 21);
        constexpr COLORREF kPanelEdgeColor = RGB(27, 37, 48);
        constexpr COLORREF kStripShadeColor = RGB(8, 12, 17);
        constexpr COLORREF kTextShadowColor = RGB(0, 0, 0);
        constexpr COLORREF kWhiteColor = RGB(255, 255, 255);
        constexpr COLORREF kStripStepColor = RGB(185, 198, 209);
        constexpr COLORREF kBrightColor = RGB(242, 245, 247);
        constexpr COLORREF kSparkColor = RGB(162, 232, 255);
        constexpr COLORREF kLagoonColor = RGB(111, 211, 224);
        constexpr COLORREF kPrismColor = RGB(91, 124, 255);
        constexpr COLORREF kMutedColor = RGB(94, 108, 123);
        constexpr COLORREF kFooterColor = RGB(142, 154, 166);
        constexpr COLORREF kPhaseDoneColor = RGB(185, 196, 206);
        constexpr COLORREF kPhaseTodoColor = RGB(74, 86, 100);
        constexpr COLORREF kTodoMarkColor = RGB(51, 64, 77);
        constexpr COLORREF kStepDoneMarkColor = RGB(79, 127, 136);
        constexpr COLORREF kStepDoneColor = RGB(154, 166, 178);
        constexpr COLORREF kStepTodoColor = RGB(70, 82, 95);
        constexpr COLORREF kPhaseTimeColor = RGB(125, 139, 153);
        constexpr COLORREF kStepTimeColor = RGB(107, 119, 133);
        constexpr COLORREF kDetailColor = RGB(127, 163, 179);
        constexpr COLORREF kSlowColor = RGB(240, 198, 110);
        constexpr COLORREF kHighlightColor = RGB(17, 29, 35);
        constexpr COLORREF kBarTrackColor = RGB(23, 32, 42);
        constexpr COLORREF kWarnFillColor = RGB(33, 33, 30);
        constexpr COLORREF kWarnEdgeColor = RGB(125, 107, 66);
        constexpr COLORREF kWarnTextColor = RGB(243, 231, 204);
        constexpr COLORREF kNoteEdgeColor = RGB(22, 32, 42);

        // ── ゲーム（96 DPI 基準） ──
        constexpr int32_t kGameLeft = 48;
        constexpr int32_t kGameRight = 720;
        constexpr int32_t kGameCreditTop = 28;
        constexpr int32_t kGameTitleTop = 88;
        constexpr int32_t kGameSubtitleTop = 150;
        constexpr int32_t kGameNoteTop = 194;
        constexpr int32_t kGameLineLeft = 52;
        constexpr int32_t kGameLineRight = 716;
        constexpr int32_t kGameLineTop = 357;
        constexpr int32_t kGameStageWidth = 168;
        constexpr int32_t kGameStageLabelTop = 372;
        constexpr int32_t kGameFooterTop = 398;
        constexpr int32_t kGameFooterBottom = 414;

        constexpr COLORREF kGameTitleColor = RGB(243, 241, 234);
        constexpr COLORREF kGameSubtitleColor = RGB(169, 167, 161);
        constexpr COLORREF kGameNoteColor = RGB(243, 235, 216);
        constexpr COLORREF kGameAccentColor = RGB(240, 198, 110);
        constexpr COLORREF kGameDotFillColor = RGB(11, 13, 16);
        constexpr COLORREF kGameTodoRingColor = RGB(72, 74, 77);
        constexpr COLORREF kGameStageTodoColor = RGB(133, 130, 123);
        constexpr COLORREF kGameStageNowColor = RGB(247, 227, 180);
        constexpr COLORREF kGameStageDoneColor = RGB(225, 221, 212);
        constexpr COLORREF kGameTipColor = RGB(185, 182, 175);
        constexpr COLORREF kGameShadeColor = RGB(5, 7, 9);

        // 画像を暗くする割合・色を抜く割合
        constexpr float kGameBrightness = 0.42f;
        constexpr float kGameDesaturate = 0.25f;

        // 画像が無いときの背景（上から下への縦のグラデーション）
        constexpr COLORREF kFallbackTopColor = RGB(27, 39, 56);
        constexpr COLORREF kFallbackBottomColor = RGB(11, 17, 24);

        constexpr const wchar_t* kFirstRunTitle = L"初回の起動";
        constexpr const wchar_t* kFirstRunText = L"　シェーダのコンパイルと画像・モデルの変換で数分かかることがあります";
        constexpr const wchar_t* kGameFirstRunText = L"はじめての起動のため、準備に少し時間がかかります。次回からはすぐに始まります";

        /// @brief 2 色を t（0〜1）で混ぜる
        COLORREF LerpColor(COLORREF a, COLORREF b, float t)
        {
            const auto mix = [t](BYTE x, BYTE y) {
                return static_cast<BYTE>(std::lround(x + (y - x) * t));
            };
            return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
        }

        /// @brief GradientFill の頂点（色は 16bit の階調）
        TRIVERTEX MakeVertex(LONG x, LONG y, COLORREF color)
        {
            TRIVERTEX vertex{};
            vertex.x = x;
            vertex.y = y;
            vertex.Red = static_cast<COLOR16>(GetRValue(color) << 8);
            vertex.Green = static_cast<COLOR16>(GetGValue(color) << 8);
            vertex.Blue = static_cast<COLOR16>(GetBValue(color) << 8);
            return vertex;
        }

        /// @brief 単色で矩形を塗る
        void FillColor(HDC dc, const RECT& rect, COLORREF color)
        {
            HBRUSH brush = CreateSolidBrush(color);
            FillRect(dc, &rect, brush);
            DeleteObject(brush);
        }

        /// @brief 1 画素幅の枠を描く
        void FrameColor(HDC dc, const RECT& rect, COLORREF color)
        {
            HBRUSH brush = CreateSolidBrush(color);
            FrameRect(dc, &rect, brush);
            DeleteObject(brush);
        }

        /// @brief COLORREF を BGRX の 1 画素にする
        uint32_t ToPixel(COLORREF color)
        {
            return GetBValue(color) | (GetGValue(color) << 8) | (GetRValue(color) << 16);
        }

        /// @brief BGRX の 1 画素に色を重ねる
        uint32_t BlendPixel(uint32_t pixel, COLORREF color, float alpha)
        {
            const auto mix = [alpha](uint32_t x, uint32_t y) {
                return static_cast<uint32_t>(std::lround(x + (static_cast<float>(y) - static_cast<float>(x)) * alpha));
            };
            const uint32_t b = mix(pixel & 0xFFu, GetBValue(color));
            const uint32_t g = mix((pixel >> 8) & 0xFFu, GetGValue(color));
            const uint32_t r = mix((pixel >> 16) & 0xFFu, GetRValue(color));
            return b | (g << 8) | (r << 16);
        }

        /// @brief 区間ごとに直線でつないだ値（points は t の小さい順の (t, 値)）
        float Piecewise(float t, std::initializer_list<std::pair<float, float>> points)
        {
            const std::pair<float, float>* previous = nullptr;
            for (const auto& point : points) {
                if (t <= point.first) {
                    if (!previous) {
                        return point.second;
                    }
                    const float span = point.first - previous->first;
                    const float u = span > 0.0f ? (t - previous->first) / span : 1.0f;
                    return previous->second + (point.second - previous->second) * u;
                }
                previous = &point;
            }
            return previous ? previous->second : 0.0f;
        }

        /// @brief BGRX の画像を半径 radius の箱で横・縦に 1 回ずつぼかす
        void BoxBlur(std::vector<uint32_t>& pixels, int32_t width, int32_t height, int32_t radius)
        {
            if (radius <= 0 || width <= 0 || height <= 0) {
                return;
            }
            std::vector<uint32_t> temp(pixels.size());
            const auto blurLine = [radius](const uint32_t* source, uint32_t* destination, int32_t count, size_t stride) {
                const auto at = [&](int32_t i) { return source[static_cast<size_t>(std::clamp(i, 0, count - 1)) * stride]; };
                const uint32_t window = static_cast<uint32_t>(radius * 2 + 1);
                uint32_t sum[3] = {};
                const auto add = [&sum](uint32_t pixel, bool remove) {
                    for (int c = 0; c < 3; ++c) {
                        const uint32_t value = (pixel >> (c * 8)) & 0xFFu;
                        sum[c] = remove ? sum[c] - value : sum[c] + value;
                    }
                };
                for (int32_t i = -radius; i <= radius; ++i) {
                    add(at(i), false);
                }
                for (int32_t i = 0; i < count; ++i) {
                    destination[static_cast<size_t>(i) * stride] =
                        (sum[0] / window) | ((sum[1] / window) << 8) | ((sum[2] / window) << 16);
                    add(at(i - radius), true);
                    add(at(i + radius + 1), false);
                }
            };
            for (int32_t y = 0; y < height; ++y) {
                const size_t row = static_cast<size_t>(y) * width;
                blurLine(pixels.data() + row, temp.data() + row, width, 1);
            }
            for (int32_t x = 0; x < width; ++x) {
                blurLine(temp.data() + x, pixels.data() + x, height, static_cast<size_t>(width));
            }
        }

        /// @brief ゲーム用に画像を沈める（色を少し抜いて暗くし、上下を暗い色へ寄せる）
        void ShadeForGame(std::vector<uint32_t>& pixels, int32_t width, int32_t height)
        {
            for (int32_t y = 0; y < height; ++y) {
                const float t = static_cast<float>(y) / (std::max)(1, height - 1);
                const float shade = Piecewise(t, { { 0.0f, 0.55f }, { 0.45f, 0.20f }, { 1.0f, 0.80f } });
                for (int32_t x = 0; x < width; ++x) {
                    uint32_t& pixel = pixels[static_cast<size_t>(y) * width + x];
                    const float b = static_cast<float>(pixel & 0xFFu);
                    const float g = static_cast<float>((pixel >> 8) & 0xFFu);
                    const float r = static_cast<float>((pixel >> 16) & 0xFFu);
                    const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                    const auto channel = [&](float c) {
                        return static_cast<uint32_t>(std::clamp(std::lround((c + (luma - c) * kGameDesaturate) * kGameBrightness), 0L, 255L));
                    };
                    pixel = BlendPixel(channel(b) | (channel(g) << 8) | (channel(r) << 16), kGameShadeColor, shade);
                }
            }
        }

        /// @brief 縦のグラデーションで画像の代わりを作る
        void FillFallback(std::vector<uint32_t>& pixels, int32_t width, int32_t height)
        {
            pixels.assign(static_cast<size_t>(width) * height, 0u);
            for (int32_t y = 0; y < height; ++y) {
                const COLORREF color = LerpColor(kFallbackTopColor, kFallbackBottomColor, static_cast<float>(y) / (std::max)(1, height - 1));
                std::fill_n(pixels.begin() + static_cast<ptrdiff_t>(y) * width, width, ToPixel(color));
            }
        }

        /// @brief 画像を読み、縦横比を保ったまま width × height を覆うように中央で切り抜いて縮める（BGRX 32bit）
        bool LoadCoverPixels(const std::filesystem::path& path, uint32_t width, uint32_t height, std::vector<uint32_t>& pixels)
        {
            using Microsoft::WRL::ComPtr;

            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            bool loaded = false;
            {
                ComPtr<IWICImagingFactory> factory;
                ComPtr<IWICBitmapDecoder> decoder;
                ComPtr<IWICBitmapFrameDecode> frame;
                UINT sourceWidth = 0;
                UINT sourceHeight = 0;
                if (SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
                    && SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
                    && SUCCEEDED(decoder->GetFrame(0, &frame))
                    && SUCCEEDED(frame->GetSize(&sourceWidth, &sourceHeight))
                    && sourceWidth > 0 && sourceHeight > 0) {
                    // 窓を覆う最小の倍率で、はみ出す分を上下か左右から均等に切り落とす
                    const double scale = (std::max)(static_cast<double>(width) / sourceWidth,
                                                    static_cast<double>(height) / sourceHeight);
                    const INT cropWidth = std::clamp(static_cast<INT>(std::lround(width / scale)), 1, static_cast<INT>(sourceWidth));
                    const INT cropHeight = std::clamp(static_cast<INT>(std::lround(height / scale)), 1, static_cast<INT>(sourceHeight));
                    const WICRect crop{
                        (static_cast<INT>(sourceWidth) - cropWidth) / 2,
                        (static_cast<INT>(sourceHeight) - cropHeight) / 2,
                        cropWidth, cropHeight };

                    ComPtr<IWICFormatConverter> converter;
                    ComPtr<IWICBitmapClipper> clipper;
                    ComPtr<IWICBitmapScaler> scaler;
                    loaded = SUCCEEDED(factory->CreateFormatConverter(&converter))
                        && SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGR,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))
                        && SUCCEEDED(factory->CreateBitmapClipper(&clipper))
                        && SUCCEEDED(clipper->Initialize(converter.Get(), &crop))
                        && SUCCEEDED(factory->CreateBitmapScaler(&scaler))
                        && SUCCEEDED(scaler->Initialize(clipper.Get(), width, height, WICBitmapInterpolationModeHighQualityCubic));
                    if (loaded) {
                        pixels.resize(static_cast<size_t>(width) * height);
                        loaded = SUCCEEDED(scaler->CopyPixels(nullptr, width * 4,
                            static_cast<UINT>(pixels.size() * sizeof(uint32_t)), reinterpret_cast<BYTE*>(pixels.data())));
                    }
                }
            }
            if (SUCCEEDED(com)) {
                ::CoUninitialize();
            }
            return loaded;
        }

        /// @brief 透過 PNG を高さ logoHeight に縮めて読む（アルファを掛けた BGRA 32bit）
        /// @param logoWidth 縮めたあとの幅を受け取る
        bool LoadLogoPixels(const std::filesystem::path& path, uint32_t logoHeight, uint32_t& logoWidth, std::vector<uint32_t>& pixels)
        {
            using Microsoft::WRL::ComPtr;

            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            bool loaded = false;
            {
                ComPtr<IWICImagingFactory> factory;
                ComPtr<IWICBitmapDecoder> decoder;
                ComPtr<IWICBitmapFrameDecode> frame;
                UINT sourceWidth = 0;
                UINT sourceHeight = 0;
                if (logoHeight > 0
                    && SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
                    && SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))
                    && SUCCEEDED(decoder->GetFrame(0, &frame))
                    && SUCCEEDED(frame->GetSize(&sourceWidth, &sourceHeight))
                    && sourceWidth > 0 && sourceHeight > 0) {
                    logoWidth = (std::max)(1u, static_cast<uint32_t>(std::lround(static_cast<double>(sourceWidth) * logoHeight / sourceHeight)));

                    ComPtr<IWICFormatConverter> converter;
                    ComPtr<IWICBitmapScaler> scaler;
                    loaded = SUCCEEDED(factory->CreateFormatConverter(&converter))
                        && SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))
                        && SUCCEEDED(factory->CreateBitmapScaler(&scaler))
                        && SUCCEEDED(scaler->Initialize(converter.Get(), logoWidth, logoHeight, WICBitmapInterpolationModeFant));
                    if (loaded) {
                        pixels.resize(static_cast<size_t>(logoWidth) * logoHeight);
                        loaded = SUCCEEDED(scaler->CopyPixels(nullptr, logoWidth * 4,
                            static_cast<UINT>(pixels.size() * sizeof(uint32_t)), reinterpret_cast<BYTE*>(pixels.data())));
                    }
                }
            }
            if (SUCCEEDED(com)) {
                ::CoUninitialize();
            }
            return loaded;
        }

        /// @brief アルファを掛けた BGRA の絵を、BGRX の画像の (left, top) へ重ねる
        void BlendPremultiplied(std::vector<uint32_t>& pixels, int32_t width, int32_t height,
                                const std::vector<uint32_t>& image, int32_t imageWidth, int32_t imageHeight, int32_t left, int32_t top)
        {
            for (int32_t y = 0; y < imageHeight; ++y) {
                const int32_t py = top + y;
                if (py < 0 || py >= height) {
                    continue;
                }
                for (int32_t x = 0; x < imageWidth; ++x) {
                    const int32_t px = left + x;
                    if (px < 0 || px >= width) {
                        continue;
                    }
                    const uint32_t source = image[static_cast<size_t>(y) * imageWidth + x];
                    const uint32_t alpha = source >> 24;
                    if (alpha == 0) {
                        continue;
                    }
                    uint32_t& pixel = pixels[static_cast<size_t>(py) * width + px];
                    const auto channel = [source, alpha, destination = pixel](int shift) {
                        const uint32_t s = (source >> shift) & 0xFFu;
                        const uint32_t d = (destination >> shift) & 0xFFu;
                        return (std::min)(255u, s + (d * (255u - alpha) + 127u) / 255u);
                    };
                    pixel = channel(0) | (channel(8) << 8) | (channel(16) << 16);
                }
            }
        }

        /// @brief 1 行の文字を描く
        void DrawLine(HDC dc, const std::wstring& text, RECT rect, HFONT font, COLORREF color, UINT format)
        {
            SelectObject(dc, font);
            SetTextColor(dc, color);
            DrawTextW(dc, text.c_str(), -1, &rect, format | DT_SINGLELINE | DT_NOPREFIX);
        }

        /// @brief 1 画素ずらした影を付けて 1 行の文字を描く（明るい画像の上でも読めるように）
        void DrawShadowedLine(HDC dc, const std::wstring& text, RECT rect, HFONT font, COLORREF color, UINT format, int32_t offset)
        {
            RECT shadow = rect;
            OffsetRect(&shadow, offset, offset);
            DrawLine(dc, text, shadow, font, kTextShadowColor, format);
            DrawLine(dc, text, rect, font, color, format);
        }

        /// @brief 1 行の文字の幅（今選んでいる字間で）
        int32_t MeasureLine(HDC dc, const std::wstring& text, HFONT font)
        {
            SelectObject(dc, font);
            RECT measured{ 0, 0, 0, 0 };
            DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            return measured.right - measured.left;
        }

        /// @brief 字体の字詰めの情報を当てずに 1 行の文字を描く（どの字も字体の送り幅と字間で並べる）
        /// @param format DT_LEFT・DT_CENTER・DT_RIGHT と DT_TOP・DT_VCENTER・DT_BOTTOM、DT_END_ELLIPSIS を見る
        void DrawPlainLine(HDC dc, const std::wstring& text, RECT rect, HFONT font, COLORREF color, UINT format)
        {
            SelectObject(dc, font);
            SetTextColor(dc, color);
            const int32_t width = rect.right - rect.left;
            std::wstring shown = text;
            SIZE size{};
            GetTextExtentPoint32W(dc, shown.c_str(), static_cast<int>(shown.size()), &size);
            if (size.cx > width && (format & DT_END_ELLIPSIS)) {
                constexpr wchar_t kEllipsis = L'…';
                SIZE ellipsis{};
                GetTextExtentPoint32W(dc, &kEllipsis, 1, &ellipsis);
                int fit = 0;
                GetTextExtentExPointW(dc, text.c_str(), static_cast<int>(text.size()), (std::max)(0, width - static_cast<int32_t>(ellipsis.cx)),
                    &fit, nullptr, &size);
                if (fit > 0 && IS_HIGH_SURROGATE(text[static_cast<size_t>(fit) - 1])) {
                    --fit;
                }
                shown = text.substr(0, static_cast<size_t>(fit)) + kEllipsis;
                GetTextExtentPoint32W(dc, shown.c_str(), static_cast<int>(shown.size()), &size);
            }

            int32_t x = rect.left;
            if (format & DT_RIGHT) {
                x = rect.right - size.cx;
            } else if (format & DT_CENTER) {
                x = rect.left + (width - size.cx) / 2;
            }
            int32_t y = rect.top;
            if (format & DT_VCENTER) {
                y = rect.top + ((rect.bottom - rect.top) - size.cy) / 2;
            } else if (format & DT_BOTTOM) {
                y = rect.bottom - size.cy;
            }
            ExtTextOutW(dc, x, y, ETO_IGNORELANGUAGE | ETO_CLIPPED, &rect, shown.c_str(), static_cast<UINT>(shown.size()), nullptr);
        }

        /// @brief DrawPlainLine で描く 1 行の文字の幅（今選んでいる字間で）
        int32_t MeasurePlainLine(HDC dc, const std::wstring& text, HFONT font)
        {
            SelectObject(dc, font);
            SIZE size{};
            GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
            return size.cx;
        }

        /// @brief ステップと工程の時間（10 秒未満は小数 3 桁）
        std::wstring FormatSeconds(double seconds)
        {
            return seconds < 10.0 ? std::format(L"{:.3f}s", seconds) : std::format(L"{:.2f}s", seconds);
        }

        /// @brief 経過時間（分:秒）
        std::wstring FormatClock(double seconds)
        {
            const auto total = static_cast<int64_t>((std::max)(0.0, seconds));
            return std::format(L"{}:{:02}", total / 60, total % 60);
        }

        /// @brief 残り時間（約 N 秒・約 M 分 SS 秒）
        std::wstring FormatRemain(double seconds)
        {
            const auto total = static_cast<int64_t>(std::lround((std::max)(0.0, seconds)));
            if (total < 60) {
                return std::format(L"約 {} 秒", total);
            }
            return std::format(L"約 {} 分 {:02} 秒", total / 60, total % 60);
        }

        /// @brief 0.45〜1 の間をゆっくり行き来する明るさ（period 秒で 1 往復）
        float Pulse(double time, double period)
        {
            const double phase = std::fmod(time, period) / period;
            return 0.45f + 0.55f * static_cast<float>(0.5 - 0.5 * std::cos(phase * 2.0 * std::numbers::pi));
        }
    }

    std::filesystem::path SplashScreen::ResolveImagePath()
    {
        std::error_code ec;
        const std::string& configured = ProjectSettings::Get().GetSplashImage();
        if (!configured.empty()) {
            std::filesystem::path path = ProjectPaths::Resolve(configured);
            if (std::filesystem::is_regular_file(path, ec)) {
                return path;
            }
        }
        std::filesystem::path fallback = ProjectPaths::Resolve(kDefaultImage);
        return std::filesystem::is_regular_file(fallback, ec) ? fallback : std::filesystem::path{};
    }

    std::span<const SplashScreen::Font> SplashScreen::GetFonts()
    {
        return kGameFonts;
    }

    const SplashScreen::Font& SplashScreen::ResolveFont()
    {
        const std::string& configured = ProjectSettings::Get().GetSplashFont();
        for (const Font& font : kGameFonts) {
            if (configured == font.id) {
                return font;
            }
        }
        return kGameFonts[0];
    }

    std::vector<std::filesystem::path> SplashScreen::ResolveFontFiles(const Font& font)
    {
        std::vector<std::filesystem::path> paths;
        for (const char* file : font.files) {
            if (file) {
                paths.push_back(ProjectPaths::Resolve(std::string(kFontFolder) + "/" + file));
            }
        }
        return paths;
    }

    SplashScreen::~SplashScreen()
    {
        Close();
    }

    int32_t SplashScreen::S(int32_t value) const
    {
        return MulDiv(value, static_cast<int32_t>(dpi_), 96);
    }

    int32_t SplashScreen::S10(int32_t tenths) const
    {
        return MulDiv(tenths, static_cast<int32_t>(dpi_), 960);
    }

    void SplashScreen::Show(HINSTANCE hInstance, Style style)
    {
        if (thread_.joinable()) {
            return;
        }

        hInstance_ = hInstance;
        style_ = style;

        // プロジェクト設定とパスは呼んだスレッドで読み、描画のスレッドには値だけを渡す
        const ProjectSettings& settings = ProjectSettings::Get();
        projectName_ = Utf8ToWide(settings.GetProjectName());
        versionText_ = L"Version " + Utf8ToWide(kEngineVersion) + L" ・ Editor";
        titleText_ = settings.GetSplashTitle().empty() ? projectName_ : Utf8ToWide(settings.GetSplashTitle());
        subtitleText_ = Utf8ToWide(settings.GetSplashSubtitle());
        // ヒントは起動のたびに 1 つ選ぶ
        const auto& tips = settings.GetSplashTips();
        tipText_ = tips.empty() ? std::wstring{} : Utf8ToWide(tips[static_cast<size_t>(GetTickCount64() % tips.size())]);
        imagePath_ = ResolveImagePath();
        logoPath_ = ProjectPaths::Resolve(kLogoImage);
        if (style == Style::Game) {
            creditText_ = DlssUpscaler::FindDll().empty() ? std::wstring{} : L"NVIDIA DLSS";
            gameFont_ = &ResolveFont();
            fontFiles_ = ResolveFontFiles(*gameFont_);
        } else {
            gameFont_ = nullptr;
            fontFiles_ = { ProjectPaths::Resolve(std::string(kFontFolder) + "/" + kNumberFontFile) };
        }

        const auto now = std::chrono::steady_clock::now();
        shownAt_ = now;
        {
            std::lock_guard lock(mutex_);
            startedAt_ = now;
            stepStartedAt_ = now;
        }

        closing_.store(false, std::memory_order_relaxed);
        std::promise<void> ready;
        std::future<void> shown = ready.get_future();
        thread_ = std::thread(&SplashScreen::ThreadMain, this, std::move(ready));
        shown.wait();
    }

    void SplashScreen::SetSteps(std::vector<Step> steps, bool firstRun)
    {
        std::vector<StepState> states;
        states.reserve(steps.size());
        for (const Step& step : steps) {
            StepState state;
            state.label = Utf8ToWide(step.label);
            state.phase = step.phase;
            state.estimate = step.estimateSeconds;
            states.push_back(std::move(state));
        }

        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(mutex_);
        steps_ = std::move(states);
        firstRun_ = firstRun;
        current_ = 0;
        finished_ = false;
        stepProgress_ = 0.0f;
        detail_.clear();
        startedAt_ = now;
        stepStartedAt_ = now;
    }

    void SplashScreen::SetStepLabel(size_t index, const std::string& label)
    {
        std::wstring wide = Utf8ToWide(label);
        std::lock_guard lock(mutex_);
        if (index < steps_.size() && !steps_[index].done) {
            steps_[index].label = std::move(wide);
        }
    }

    void SplashScreen::BeginStep(size_t index)
    {
        std::lock_guard lock(mutex_);
        if (index == current_ || index > steps_.size()) {
            return;
        }
        for (size_t i = 0; i < (std::min)(index, steps_.size()); ++i) {
            steps_[i].done = true;
        }
        current_ = index;
        stepStartedAt_ = std::chrono::steady_clock::now();
        stepProgress_ = 0.0f;
        detail_.clear();
    }

    void SplashScreen::EndStep(size_t index, double seconds)
    {
        std::lock_guard lock(mutex_);
        if (index >= steps_.size()) {
            return;
        }
        steps_[index].done = true;
        steps_[index].seconds = seconds;
        if (index >= current_) {
            current_ = index + 1;
            stepStartedAt_ = std::chrono::steady_clock::now();
            stepProgress_ = 0.0f;
            detail_.clear();
        }
    }

    void SplashScreen::SetDetail(const std::string& detail)
    {
        std::wstring wide = Utf8ToWide(detail);
        std::lock_guard lock(mutex_);
        detail_ = std::move(wide);
    }

    void SplashScreen::SetStepProgress(float progress)
    {
        std::lock_guard lock(mutex_);
        stepProgress_ = std::clamp(progress, 0.0f, 1.0f);
    }

    void SplashScreen::Finish()
    {
        std::lock_guard lock(mutex_);
        for (StepState& step : steps_) {
            step.done = true;
        }
        current_ = steps_.size();
        finished_ = true;
        finishedAt_ = std::chrono::steady_clock::now();
        detail_.clear();
    }

    void SplashScreen::Close()
    {
        if (!thread_.joinable()) {
            return;
        }
        closing_.store(true, std::memory_order_release);
        if (threadId_ != 0) {
            // 描画のスレッドの待ちを起こす
            PostThreadMessageW(threadId_, WM_NULL, 0, 0);
        }
        thread_.join();
        hwnd_ = nullptr;
        threadId_ = 0;
    }

    void SplashScreen::ThreadMain(std::promise<void> ready)
    {
        ::SetThreadDescription(::GetCurrentThread(), L"CoreEngine Splash");
        ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        threadId_ = ::GetCurrentThreadId();

        CreateSplashWindow();
        ready.set_value();
        if (!hwnd_) {
            DestroyResources();
            return;
        }

        while (!closing_.load(std::memory_order_acquire)) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Repaint();
            MsgWaitForMultipleObjects(0, nullptr, FALSE, kFrameIntervalMs, QS_ALLINPUT);
        }

        DestroyWindow(hwnd_);
        DestroyResources();
    }

    void SplashScreen::CreateSplashWindow()
    {
        static bool isClassRegistered = false;
        if (!isClassRegistered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(WNDCLASSEXW);
            wc.lpfnWndProc = &SplashScreen::WindowProc;
            wc.hInstance = hInstance_;
            wc.lpszClassName = kSplashClassName;
            wc.hCursor = LoadCursor(nullptr, IDC_WAIT);
            // 背景は自前で塗る（WM_ERASEBKGND を潰してちらつきを消す）
            wc.hbrBackground = nullptr;
            RegisterClassExW(&wc);
            isClassRegistered = true;
        }

        // メインのモニター（メインウィンドウを出すモニター）の中央に出す（作業領域基準）
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(MONITORINFO);
        RECT area{ 0, 0, 1280, 720 };
        if (GetMonitorInfo(WinApp::GetPrimaryMonitor(), &monitorInfo)) {
            area = monitorInfo.rcWork;
        }

        width_ = kBaseWidth;
        height_ = kBaseHeight;
        hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            kSplashClassName,
            L"",
            WS_POPUP,
            area.left + ((area.right - area.left) - width_) / 2,
            area.top + ((area.bottom - area.top) - height_) / 2,
            width_, height_,
            nullptr, nullptr, hInstance_, this);
        if (!hwnd_) {
            return;
        }

        // DPI はウィンドウを作ってからでないと確定しない。実サイズへ作り直す
        dpi_ = GetDpiForWindow(hwnd_);
        if (dpi_ == 0) {
            dpi_ = 96;
        }
        if (dpi_ != 96) {
            width_ = S(kBaseWidth);
            height_ = S(kBaseHeight);
            SetWindowPos(hwnd_, HWND_TOPMOST,
                area.left + ((area.right - area.left) - width_) / 2,
                area.top + ((area.bottom - area.top) - height_) / 2,
                width_, height_, SWP_NOACTIVATE);
        }

        const auto font = [this](int32_t tenths, int32_t weight, const wchar_t* face) {
            return CreateFontW(-S10(tenths), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
        };
        // 同梱の字体を読めなければ Windows の字体で描く
        const bool fontsLoaded = LoadFontFiles();
        fonts_.assign(kFontCount, nullptr);
        fonts_[kFontStripTitle] = font(130, FW_BOLD, kUiFace);
        fonts_[kFontStripSmall] = font(115, FW_NORMAL, kUiFace);
        fonts_[kFontStripPhase] = font(220, FW_BOLD, kUiFace);
        fonts_[kFontStripVersion] = font(110, FW_NORMAL, kUiFace);
        fonts_[kFontHeader] = font(120, FW_SEMIBOLD, kUiFace);
        fonts_[kFontHeaderCount] = font(110, FW_NORMAL, kUiFace);
        fonts_[kFontNote] = font(115, FW_NORMAL, kUiFace);
        fonts_[kFontNoteBold] = font(115, FW_BOLD, kUiFace);
        fonts_[kFontIcon] = font(130, FW_NORMAL, kSymbolFace);
        fonts_[kFontMark] = font(105, FW_NORMAL, kSymbolFace);
        fonts_[kFontPhaseRow] = font(115, FW_SEMIBOLD, kUiFace);
        fonts_[kFontPhaseRowBold] = font(115, FW_BOLD, kUiFace);
        fonts_[kFontStepRow] = font(110, FW_NORMAL, kUiFace);
        fonts_[kFontMeta] = font(105, FW_NORMAL, kUiFace);
        fonts_[kFontTime] = font(110, FW_NORMAL, kMonoFace);
        fonts_[kFontDetail] = font(105, FW_NORMAL, kUiFace);
        fonts_[kFontPercent] = fontsLoaded ? font(150, FW_NORMAL, kLogoFace) : font(170, FW_NORMAL, kNumberFace);
        fonts_[kFontFooter] = font(115, FW_NORMAL, kUiFace);
        if (gameFont_ && fontsLoaded) {
            const Font& game = *gameFont_;
            // 英字だけの題名は英字用の字体で描く（日本語の字を持たない字体があるため）
            const bool latinTitle = game.latinFace && std::all_of(titleText_.begin(), titleText_.end(),
                [](wchar_t c) { return c < 0x80; });
            fonts_[kFontGameTitle] = latinTitle ? font(game.latinTitleSize, FW_NORMAL, game.latinFace)
                                                : font(game.titleSize, game.boldWeight, game.boldFace);
            fonts_[kFontGameSubtitle] = font(130, game.regularWeight, game.regularFace);
            fonts_[kFontGameStage] = font(125, game.regularWeight, game.regularFace);
            fonts_[kFontGameStageBold] = font(125, game.boldWeight, game.boldFace);
            fonts_[kFontGamePercent] = game.latinFace ? font(130, FW_NORMAL, game.latinFace)
                                                      : font(130, game.regularWeight, game.regularFace);
            fonts_[kFontGameNote] = font(120, game.regularWeight, game.regularFace);
            fonts_[kFontGameTipLabel] = font(115, game.boldWeight, game.boldFace);
            fonts_[kFontGameTip] = font(115, game.regularWeight, game.regularFace);
            titleSpacing_ = game.titleSpacing;
        } else {
            fonts_[kFontGameTitle] = font(400, FW_BOLD, kUiFace);
            fonts_[kFontGameSubtitle] = font(130, FW_NORMAL, kUiFace);
            fonts_[kFontGameStage] = font(125, FW_NORMAL, kUiFace);
            fonts_[kFontGameStageBold] = font(125, FW_BOLD, kUiFace);
            fonts_[kFontGamePercent] = font(130, FW_NORMAL, kNumberFace);
            fonts_[kFontGameNote] = font(115, FW_NORMAL, kUiFace);
            fonts_[kFontGameTipLabel] = font(115, FW_BOLD, kUiFace);
            fonts_[kFontGameTip] = font(115, FW_NORMAL, kUiFace);
            titleSpacing_ = kFallbackTitleSpacing;
        }

        BuildBackdrop();

        // 裏の画面は画素を直接触れる DIB にする（丸と半透明の帯を描くため）
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width_;
        info.bmiHeader.biHeight = -height_;   // 負の高さ＝上の行から並べる
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        backBuffer_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        backBits_ = static_cast<uint32_t*>(bits);
        backDC_ = CreateCompatibleDC(nullptr);
        if (backDC_ && backBuffer_) {
            backOld_ = SelectObject(backDC_, backBuffer_);
        }

        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        Repaint();
    }

    void SplashScreen::BuildBackdrop()
    {
        const auto width = static_cast<uint32_t>(width_);
        const auto height = static_cast<uint32_t>(height_);
        std::vector<uint32_t> image;
        if (imagePath_.empty() || !LoadCoverPixels(imagePath_, width, height, image)) {
            FillFallback(image, width_, height_);
        }

        if (style_ == Style::Game) {
            // 題名と文字が主役になるよう、画像はぼかして暗く沈める
            const int32_t radius = (std::max)(1, S(2));
            BoxBlur(image, width_, height_, radius);
            BoxBlur(image, width_, height_, radius);
            ShadeForGame(image, width_, height_);
            backdropPixels_ = std::move(image);
            return;
        }

        // 左の帯は画像の右寄りを切り出し、上下を暗くする。右は起動ログの地
        backdropPixels_.assign(static_cast<size_t>(width) * height, ToPixel(kPanelColor));
        const int32_t stripWidth = (std::min)(S(kStripWidth), width_);
        const int32_t offset = (std::min)(S(kStripImageOffset), width_ - stripWidth);
        for (int32_t y = 0; y < height_; ++y) {
            const float t = static_cast<float>(y) / (std::max)(1, height_ - 1);
            const float shade = Piecewise(t, { { 0.0f, 0.55f }, { 0.30f, 0.0f }, { 0.55f, 0.20f }, { 1.0f, 0.92f } });
            uint32_t* row = backdropPixels_.data() + static_cast<size_t>(y) * width;
            const uint32_t* source = image.data() + static_cast<size_t>(y) * width + offset;
            for (int32_t x = 0; x < stripWidth; ++x) {
                row[x] = BlendPixel(source[x], kStripShadeColor, shade);
            }
            if (stripWidth < width_) {
                row[stripWidth] = ToPixel(kPanelEdgeColor);
            }
        }

        // 帯の下にロゴを描き込む
        std::vector<uint32_t> logo;
        uint32_t logoWidth = 0;
        const auto logoHeight = static_cast<uint32_t>(S(kLogoHeight));
        hasLogo_ = LoadLogoPixels(logoPath_, logoHeight, logoWidth, logo);
        if (hasLogo_) {
            BlendPremultiplied(backdropPixels_, width_, height_, logo, static_cast<int32_t>(logoWidth), static_cast<int32_t>(logoHeight),
                S(kStripLeft), S(kLogoTop));
        }
    }

    SplashScreen::Snapshot SplashScreen::TakeSnapshot() const
    {
        const auto now = std::chrono::steady_clock::now();
        Snapshot snapshot;
        std::lock_guard lock(mutex_);
        snapshot.steps = steps_;
        snapshot.current = current_;
        snapshot.finished = finished_;
        snapshot.firstRun = firstRun_;
        snapshot.elapsed = std::chrono::duration<double>((finished_ ? finishedAt_ : now) - startedAt_).count();
        snapshot.stepSpent = std::chrono::duration<double>(now - stepStartedAt_).count();
        snapshot.stepProgress = stepProgress_;
        snapshot.detail = detail_;
        return snapshot;
    }

    void SplashScreen::Estimate(const Snapshot& snapshot, float& progress, double& remain) const
    {
        remain = -1.0;
        const size_t count = snapshot.steps.size();
        if (snapshot.finished) {
            progress = 1.0f;
            remain = 0.0;
            return;
        }
        if (count == 0) {
            progress = 0.0f;
            return;
        }

        const size_t current = (std::min)(snapshot.current, count);
        double total = 0.0;
        bool hasEstimates = true;
        for (const StepState& step : snapshot.steps) {
            hasEstimates = hasEstimates && step.estimate > 0.0;
            total += step.estimate;
        }
        if (!hasEstimates || total <= 0.0) {
            // 前回の記録が無ければステップの数で割る
            progress = std::clamp((static_cast<float>(current) + snapshot.stepProgress) / static_cast<float>(count), 0.0f, 1.0f);
            return;
        }

        // 済んだステップは前回の時間ぶん、今のステップは報告された進み具合と経過時間（前回の 9 割まで）の大きい方で進める
        constexpr double kElapsedCap = 0.9;
        double done = 0.0;
        for (size_t i = 0; i < current; ++i) {
            done += snapshot.steps[i].estimate;
        }
        double inStep = 0.0;
        if (current < count) {
            const double estimate = snapshot.steps[current].estimate;
            inStep = (std::max)(snapshot.stepProgress * estimate, (std::min)(snapshot.stepSpent, estimate * kElapsedCap));
        }
        progress = std::clamp(static_cast<float>((done + inStep) / total), 0.0f, 1.0f);
        if (!snapshot.firstRun) {
            remain = (std::max)(0.0, total - done - inStep);
        }
    }

    void SplashScreen::Repaint()
    {
        if (!hwnd_) {
            return;
        }
        HDC dc = GetDC(hwnd_);
        if (!dc) {
            return;
        }
        Render(dc);
        ReleaseDC(hwnd_, dc);
    }

    void SplashScreen::Render(HDC targetDC)
    {
        if (!backDC_ || !backBits_ || backdropPixels_.size() != static_cast<size_t>(width_) * height_) {
            return;
        }

        // 組み立て済みの背景を敷く
        GdiFlush();
        std::memcpy(backBits_, backdropPixels_.data(), backdropPixels_.size() * sizeof(uint32_t));

        const Snapshot snapshot = TakeSnapshot();
        float progress = 0.0f;
        double remain = -1.0;
        Estimate(snapshot, progress, remain);
        shownProgress_ = (std::max)(shownProgress_, progress);
        const double time = std::chrono::duration<double>(std::chrono::steady_clock::now() - shownAt_).count();

        SetBkMode(backDC_, TRANSPARENT);
        if (style_ == Style::Game) {
            DrawGame(backDC_, snapshot, shownProgress_, time);
        } else {
            DrawEditor(backDC_, snapshot, shownProgress_, remain, time);
        }

        GdiFlush();
        BitBlt(targetDC, 0, 0, width_, height_, backDC_, 0, 0, SRCCOPY);
    }

    void SplashScreen::BlendRect(RECT rect, COLORREF color, float alpha)
    {
        GdiFlush();
        rect.left = std::clamp<LONG>(rect.left, 0, width_);
        rect.right = std::clamp<LONG>(rect.right, 0, width_);
        rect.top = std::clamp<LONG>(rect.top, 0, height_);
        rect.bottom = std::clamp<LONG>(rect.bottom, 0, height_);
        for (LONG y = rect.top; y < rect.bottom; ++y) {
            uint32_t* row = backBits_ + static_cast<size_t>(y) * width_;
            for (LONG x = rect.left; x < rect.right; ++x) {
                row[x] = BlendPixel(row[x], color, alpha);
            }
        }
    }

    void SplashScreen::DrawDot(float centerX, float centerY, float radius, float ring, COLORREF ringColor, COLORREF fillColor, float alpha)
    {
        GdiFlush();
        const int32_t left = (std::max)(0, static_cast<int32_t>(std::floor(centerX - radius - 1.0f)));
        const int32_t right = (std::min)(width_, static_cast<int32_t>(std::ceil(centerX + radius + 1.0f)));
        const int32_t top = (std::max)(0, static_cast<int32_t>(std::floor(centerY - radius - 1.0f)));
        const int32_t bottom = (std::min)(height_, static_cast<int32_t>(std::ceil(centerY + radius + 1.0f)));
        for (int32_t y = top; y < bottom; ++y) {
            uint32_t* row = backBits_ + static_cast<size_t>(y) * width_;
            for (int32_t x = left; x < right; ++x) {
                const float distance = std::hypot(static_cast<float>(x) + 0.5f - centerX, static_cast<float>(y) + 0.5f - centerY);
                const float outer = std::clamp(radius - distance + 0.5f, 0.0f, 1.0f);
                if (outer <= 0.0f) {
                    continue;
                }
                const float inner = std::clamp(radius - ring - distance + 0.5f, 0.0f, 1.0f);
                uint32_t pixel = BlendPixel(row[x], ringColor, (outer - inner) * alpha);
                row[x] = BlendPixel(pixel, fillColor, inner * alpha);
            }
        }
    }

    void SplashScreen::DrawEditor(HDC dc, const Snapshot& snapshot, float progress, double remain, double time)
    {
        constexpr UINT kLeft = DT_LEFT | DT_VCENTER;
        constexpr UINT kRight = DT_RIGHT | DT_VCENTER;
        const int32_t shadowOffset = (std::max)(1, S(1));

        // ステップを工程ごとにまとめる（工程は積んだ順に並んでいる）
        struct Group {
            StartupPhase phase;
            size_t first;
            size_t count;
        };
        std::vector<Group> groups;
        for (size_t i = 0; i < snapshot.steps.size(); ++i) {
            if (groups.empty() || groups.back().phase != snapshot.steps[i].phase) {
                groups.push_back(Group{ snapshot.steps[i].phase, i, 0 });
            }
            ++groups.back().count;
        }
        const size_t stepCount = snapshot.steps.size();
        const size_t current = snapshot.finished ? stepCount : (std::min)(snapshot.current, stepCount);
        size_t currentGroup = groups.size();
        for (size_t g = 0; g < groups.size(); ++g) {
            if (current >= groups[g].first && current < groups[g].first + groups[g].count) {
                currentGroup = g;
            }
        }
        const float pulse = Pulse(time, 1.1);

        // ── 左の帯：プロジェクト名・今の工程・ロゴ・版 ──
        const int32_t stripLeft = S(kStripLeft);
        const int32_t stripRight = S(kStripWidth - kStripLeft);
        DrawShadowedLine(dc, projectName_, RECT{ stripLeft, S(14), stripRight, S(34) }, fonts_[kFontStripTitle], kWhiteColor,
            kLeft | DT_END_ELLIPSIS, shadowOffset);

        const size_t groupCount = groups.size();
        const bool allDone = currentGroup >= groupCount;
        const std::wstring stepNumber = std::format(L"{} / {} 工程", allDone ? groupCount : currentGroup + 1, groupCount);
        const std::wstring phaseName = allDone ? std::wstring(L"準備完了") : Utf8ToWide(GetStartupPhaseName(groups[currentGroup].phase));
        DrawShadowedLine(dc, stepNumber, RECT{ stripLeft, S(280), stripRight, S(297) }, fonts_[kFontStripSmall], kStripStepColor,
            kLeft, shadowOffset);
        DrawShadowedLine(dc, phaseName, RECT{ stripLeft, S(297), stripRight, S(329) }, fonts_[kFontStripPhase], kBrightColor,
            kLeft | DT_END_ELLIPSIS, shadowOffset);
        if (!hasLogo_) {
            DrawShadowedLine(dc, kEngineName, RECT{ stripLeft, S(kLogoTop), stripRight, S(kLogoTop + kLogoHeight) },
                fonts_[kFontStripPhase], kWhiteColor, kLeft, shadowOffset);
        }
        DrawLine(dc, versionText_, RECT{ stripLeft, S(396), stripRight, S(412) }, fonts_[kFontStripVersion], kFooterColor, kLeft);

        // ── 右の起動ログ：見出しとステップの数 ──
        const int32_t left = S(kPanelLeft);
        const int32_t right = S(kPanelRight);
        DrawLine(dc, L"起動ログ", RECT{ left, S(12), right, S(30) }, fonts_[kFontHeader], kSparkColor, kLeft);
        DrawLine(dc, std::format(L"{} / {} ステップ", current, stepCount), RECT{ left, S(12), right, S(30) },
            fonts_[kFontHeaderCount], kMutedColor, kRight);

        // ── 初回の警告か、前回の記録の知らせ ──
        const RECT box{ left, S(kBoxTop), right, S(kBoxBottom) };
        if (snapshot.firstRun) {
            FillColor(dc, box, kWarnFillColor);
            FrameColor(dc, box, kWarnEdgeColor);
            DrawLine(dc, L"⚠", RECT{ left + S(10), box.top, left + S(28), box.bottom }, fonts_[kFontIcon], kSlowColor, kLeft);
            const int32_t textLeft = left + S(32);
            DrawLine(dc, kFirstRunTitle, RECT{ textLeft, box.top, right, box.bottom }, fonts_[kFontNoteBold], kSlowColor, kLeft);
            const int32_t restLeft = textLeft + MeasureLine(dc, kFirstRunTitle, fonts_[kFontNoteBold]);
            DrawLine(dc, kFirstRunText, RECT{ restLeft, box.top, right - S(8), box.bottom }, fonts_[kFontNote], kWarnTextColor,
                kLeft | DT_END_ELLIPSIS);
        } else {
            double previous = 0.0;
            bool hasPrevious = !snapshot.steps.empty();
            for (const StepState& step : snapshot.steps) {
                hasPrevious = hasPrevious && step.estimate > 0.0;
                previous += step.estimate;
            }
            FrameColor(dc, box, kNoteEdgeColor);
            const std::wstring note = hasPrevious
                ? std::format(L"前回の起動は {:.1f} 秒。この記録から残り時間を出しています", previous)
                : std::wstring(L"前回の起動の記録が無いので、残り時間はまだ出せません");
            DrawLine(dc, note, RECT{ left + S(10), box.top, right - S(8), box.bottom }, fonts_[kFontNote], kMutedColor,
                kLeft | DT_END_ELLIPSIS);
        }

        // ── 工程とステップの行 ──
        struct Row {
            std::wstring mark;
            COLORREF markColor = kTodoMarkColor;
            std::wstring label;
            std::wstring meta;
            std::wstring time;
            COLORREF color = kBrightColor;
            COLORREF timeColor = kPhaseTimeColor;
            int32_t indent = 0;
            FontId font = kFontStepRow;
            bool highlight = false;
            float alpha = 1.0f;
        };
        int32_t rowTop = S(kRowTop);
        const auto drawRow = [&](const Row& row) {
            const int32_t top = rowTop;
            const int32_t bottom = top + S(kRowHeight);
            rowTop += S(kRowPitch);
            const COLORREF background = row.highlight ? kHighlightColor : kPanelColor;
            if (row.highlight) {
                FillColor(dc, RECT{ left, top, right, bottom }, background);
            }
            const auto fade = [&](COLORREF color) { return row.alpha >= 1.0f ? color : LerpColor(background, color, row.alpha); };
            const int32_t x = left + S(row.indent);
            if (!row.mark.empty()) {
                DrawLine(dc, row.mark, RECT{ x, top, x + S(14), bottom }, fonts_[kFontMark], fade(row.markColor), kLeft);
            }
            const int32_t timeLeft = right - S(kTimeWidth);
            if (!row.time.empty()) {
                DrawLine(dc, row.time, RECT{ timeLeft, top, right, bottom }, fonts_[kFontTime], fade(row.timeColor), kRight);
            }
            int32_t labelRight = timeLeft - S(8);
            if (!row.meta.empty()) {
                DrawLine(dc, row.meta, RECT{ x, top, labelRight, bottom }, fonts_[kFontMeta], fade(kMutedColor), kRight);
                labelRight -= MeasureLine(dc, row.meta, fonts_[kFontMeta]) + S(10);
            }
            const int32_t labelLeft = row.mark.empty() ? x : x + S(20);
            DrawLine(dc, row.label, RECT{ labelLeft, top, labelRight, bottom }, fonts_[row.font], fade(row.color),
                kLeft | DT_END_ELLIPSIS);
        };

        double totalSeconds = 0.0;
        for (const StepState& step : snapshot.steps) {
            totalSeconds += step.seconds;
        }

        for (size_t g = 0; g < groups.size(); ++g) {
            const Group& group = groups[g];
            const std::wstring name = Utf8ToWide(GetStartupPhaseName(group.phase));
            double groupSeconds = 0.0;
            size_t groupDone = 0;
            for (size_t i = group.first; i < group.first + group.count; ++i) {
                if (i < current) {
                    groupSeconds += snapshot.steps[i].seconds;
                    ++groupDone;
                }
            }

            if (g < currentGroup) {
                Row row;
                row.mark = L"✓";
                row.markColor = kLagoonColor;
                row.label = name;
                row.meta = std::format(L"{} ステップ", group.count);
                row.time = FormatSeconds(groupSeconds);
                row.color = kPhaseDoneColor;
                row.timeColor = groupSeconds >= kSlowSeconds ? kSlowColor : kPhaseTimeColor;
                row.font = kFontPhaseRow;
                drawRow(row);
                continue;
            }
            if (g > currentGroup) {
                Row row;
                row.mark = L"·";
                row.label = name;
                row.meta = std::format(L"{} ステップ", group.count);
                row.color = kPhaseTodoColor;
                row.font = kFontPhaseRow;
                drawRow(row);
                continue;
            }

            // 今の工程は見出しを光らせ、今のステップの前後を開いて見せる
            Row head;
            head.mark = L"▾";
            head.markColor = kSparkColor;
            head.label = name;
            head.meta = std::format(L"{} / {} ステップ", groupDone, group.count);
            head.time = FormatSeconds(groupSeconds + snapshot.stepSpent);
            head.color = kBrightColor;
            head.timeColor = kSparkColor;
            head.font = kFontPhaseRowBold;
            head.highlight = true;
            drawRow(head);

            const auto position = static_cast<int32_t>(current - group.first);
            const auto count = static_cast<int32_t>(group.count);
            const int32_t from = (std::max)(0, (std::min)(position - kOpenStepCount / 2, count - kOpenStepCount));
            const int32_t to = (std::min)(count, from + kOpenStepCount);
            for (int32_t q = from; q < to; ++q) {
                const size_t index = group.first + static_cast<size_t>(q);
                const StepState& step = snapshot.steps[index];
                Row row;
                row.label = step.label;
                row.indent = 18;
                if (index < current) {
                    row.mark = L"✓";
                    row.markColor = kStepDoneMarkColor;
                    row.time = FormatSeconds(step.seconds);
                    row.color = kStepDoneColor;
                    row.timeColor = step.seconds >= kSlowSeconds ? kSlowColor : kStepTimeColor;
                } else if (index == current) {
                    row.mark = L"▸";
                    row.markColor = kSparkColor;
                    row.time = FormatSeconds(snapshot.stepSpent);
                    row.color = kBrightColor;
                    row.timeColor = kSparkColor;
                    row.alpha = pulse;
                } else {
                    row.mark = L"·";
                    row.color = kStepTodoColor;
                }
                drawRow(row);

                if (index == current && !snapshot.detail.empty()) {
                    Row detail;
                    detail.label = L"└ " + snapshot.detail;
                    detail.color = kDetailColor;
                    detail.indent = 56;
                    detail.font = kFontDetail;
                    drawRow(detail);
                }
            }
        }

        if (snapshot.finished) {
            Row row;
            row.label = L"完了　エディタを開いています";
            row.time = FormatSeconds(totalSeconds);
            row.color = kLagoonColor;
            row.timeColor = kLagoonColor;
            row.indent = 20;
            row.font = kFontPhaseRow;
            drawRow(row);
        }

        // ── 下の進み具合の線・割合・経過と残り ──
        const RECT track{ left, S(kBarTop), right, S(kBarTop) + (std::max)(1, S(kBarHeight)) };
        FillColor(dc, track, kBarTrackColor);
        const int32_t fillRight = left + static_cast<int32_t>(std::lround((right - left) * progress));
        if (fillRight > left) {
            TRIVERTEX vertices[2]{
                MakeVertex(left, track.top, kPrismColor),
                MakeVertex(fillRight, track.bottom, kLagoonColor),
            };
            GRADIENT_RECT gradient{ 0, 1 };
            GradientFill(dc, vertices, 2, &gradient, 1, GRADIENT_FILL_RECT_H);
        }

        const RECT footer{ left, S(396), right, S(420) };
        DrawLine(dc, std::format(L"{}%", static_cast<int32_t>(progress * 100.0f + 0.5f)), footer, fonts_[kFontPercent], kBrightColor,
            DT_LEFT | DT_BOTTOM);
        std::wstring times = L"経過 " + FormatClock(snapshot.elapsed);
        if (remain >= 0.0 && !snapshot.finished) {
            times += L"　残り " + FormatRemain(remain);
        }
        DrawLine(dc, times, RECT{ left, footer.top, right, footer.bottom - S(2) }, fonts_[kFontFooter], kFooterColor, DT_RIGHT | DT_BOTTOM);
    }

    void SplashScreen::DrawGame(HDC dc, const Snapshot& snapshot, float progress, double time)
    {
        const int32_t left = S(kGameLeft);
        const int32_t right = S(kGameRight);

        // 題名と小見出し（字間を広げる）
        SetTextCharacterExtra(dc, S(titleSpacing_));
        DrawPlainLine(dc, titleText_, RECT{ left, S(kGameTitleTop), right, S(kGameSubtitleTop) }, fonts_[kFontGameTitle], kGameTitleColor,
            DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
        if (!subtitleText_.empty()) {
            SetTextCharacterExtra(dc, S(3));
            DrawPlainLine(dc, subtitleText_, RECT{ left + S(2), S(kGameSubtitleTop), right, S(kGameSubtitleTop + 20) }, fonts_[kFontGameSubtitle],
                kGameSubtitleColor, DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
        }
        SetTextCharacterExtra(dc, 0);
        if (!creditText_.empty()) {
            DrawPlainLine(dc, creditText_, RECT{ left, S(kGameCreditTop), right, S(kGameCreditTop + 20) }, fonts_[kFontGameNote],
                kGameNoteColor, DT_RIGHT | DT_TOP);
        }

        // 初回の知らせ
        if (snapshot.firstRun) {
            const RECT line{ left, S(kGameNoteTop), right, S(kGameNoteTop + 20) };
            DrawLine(dc, L"\U0001F552", RECT{ left, line.top, left + S(20), line.bottom }, fonts_[kFontIcon], kGameAccentColor,
                DT_LEFT | DT_VCENTER);
            DrawPlainLine(dc, kGameFirstRunText, RECT{ left + S(22), line.top, right, line.bottom }, fonts_[kFontGameNote], kGameNoteColor,
                DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }

        // 4 つの段階：今どこまで来たか
        const size_t stepCount = snapshot.steps.size();
        uint32_t currentStage = kStartupStageCount;
        if (!snapshot.finished && snapshot.current < stepCount) {
            currentStage = GetStartupStage(snapshot.steps[snapshot.current].phase);
        }

        const int32_t lineLeft = S(kGameLineLeft);
        const int32_t lineRight = S(kGameLineRight);
        const int32_t lineTop = S(kGameLineTop);
        const int32_t lineBottom = lineTop + (std::max)(1, S(2));
        BlendRect(RECT{ lineLeft, lineTop, lineRight, lineBottom }, kWhiteColor, 0.14f);
        const int32_t fillRight = lineLeft + static_cast<int32_t>(std::lround((lineRight - lineLeft) * progress));
        if (fillRight > lineLeft) {
            FillColor(dc, RECT{ lineLeft, lineTop, fillRight, lineBottom }, kGameAccentColor);
        }

        const float pulse = Pulse(time, 1.0);
        const float dotRadius = static_cast<float>(S(10)) * 0.5f;
        const float dotRing = static_cast<float>((std::max)(1, S(2)));
        const float dotCenterY = static_cast<float>(lineTop) + static_cast<float>(lineBottom - lineTop) * 0.5f;
        for (uint32_t stage = 0; stage < kStartupStageCount; ++stage) {
            const int32_t stageLeft = left + S(kGameStageWidth) * static_cast<int32_t>(stage);
            const float centerX = static_cast<float>(stageLeft) + dotRadius;
            const bool done = stage < currentStage;
            const bool now = stage == currentStage;
            if (done) {
                DrawDot(centerX, dotCenterY, dotRadius, dotRing, kGameAccentColor, kGameAccentColor, 1.0f);
            } else if (now) {
                DrawDot(centerX, dotCenterY, dotRadius, dotRing, kGameAccentColor, kGameDotFillColor, pulse);
            } else {
                DrawDot(centerX, dotCenterY, dotRadius, dotRing, kGameTodoRingColor, kGameDotFillColor, 1.0f);
            }

            std::wstring name = Utf8ToWide(GetStartupStageName(stage));
            if (now && snapshot.firstRun && stage == 1) {
                name = L"グラフィックを最適化中";
            }
            SetTextCharacterExtra(dc, S(1));
            DrawPlainLine(dc, name, RECT{ stageLeft, S(kGameStageLabelTop), stageLeft + S(kGameStageWidth), S(kGameStageLabelTop + 20) },
                fonts_[now ? kFontGameStageBold : kFontGameStage],
                done ? kGameStageDoneColor : (now ? kGameStageNowColor : kGameStageTodoColor), DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
            SetTextCharacterExtra(dc, 0);
        }

        // 下：ヒントと割合
        const RECT footer{ left, S(kGameFooterTop), right, S(kGameFooterBottom) };
        if (!tipText_.empty()) {
            const std::wstring tipLabel = L"ヒント";
            DrawPlainLine(dc, tipLabel, footer, fonts_[kFontGameTipLabel], kGameAccentColor, DT_LEFT | DT_VCENTER);
            const int32_t tipLeft = left + MeasurePlainLine(dc, tipLabel, fonts_[kFontGameTipLabel]) + S(10);
            DrawPlainLine(dc, tipText_, RECT{ tipLeft, footer.top, right - S(80), footer.bottom }, fonts_[kFontGameTip], kGameTipColor,
                DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }
        DrawPlainLine(dc, std::format(L"{}%", static_cast<int32_t>(progress * 100.0f + 0.5f)), footer, fonts_[kFontGamePercent], kGameTitleColor,
            DT_RIGHT | DT_VCENTER);
    }

    bool SplashScreen::LoadFontFiles()
    {
        bool loadedAll = !fontFiles_.empty();
        for (const std::filesystem::path& file : fontFiles_) {
            if (AddFontResourceExW(file.c_str(), FR_PRIVATE, nullptr) > 0) {
                loadedFontFiles_.push_back(file);
            } else {
                loadedAll = false;
            }
        }
        return loadedAll;
    }

    void SplashScreen::DestroyResources()
    {
        for (HFONT& font : fonts_) {
            if (font) {
                DeleteObject(font);
                font = nullptr;
            }
        }
        fonts_.clear();
        for (const std::filesystem::path& file : loadedFontFiles_) {
            RemoveFontResourceExW(file.c_str(), FR_PRIVATE, nullptr);
        }
        loadedFontFiles_.clear();
        if (backDC_) {
            if (backOld_) {
                SelectObject(backDC_, backOld_);
                backOld_ = nullptr;
            }
            DeleteDC(backDC_);
            backDC_ = nullptr;
        }
        if (backBuffer_) {
            DeleteObject(backBuffer_);
            backBuffer_ = nullptr;
            backBits_ = nullptr;
        }
        backdropPixels_.clear();
    }

    LRESULT CALLBACK SplashScreen::WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        if (msg == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        }

        auto* self = reinterpret_cast<SplashScreen*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        switch (msg) {
        case WM_ERASEBKGND:
            // 背景は Render が全面塗るので、ここで塗ると二度手間＝ちらつきになる
            return 1;

        case WM_PAINT:
            if (self) {
                PAINTSTRUCT ps{};
                HDC dc = BeginPaint(hwnd, &ps);
                self->Render(dc);
                EndPaint(hwnd, &ps);
                return 0;
            }
            break;

        case WM_CLOSE:
            // 起動シーケンスの途中で閉じられると、初期化済み／未初期化が混ざった状態で
            // 終了処理へ入ってしまう。スプラッシュは Alt+F4 では閉じない
            return 0;

        case WM_DESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        }

        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}
