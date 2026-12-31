#pragma once
#include <Windows.h>
#include <cstdint>
#include <dwrite.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "CompositionCanvas.h"

namespace CoreEngine
{
    /// @brief 書き出したゲームの起動画面の絵（エンジンのロゴが組み上がるアニメーションと、下の読み込みのメーター）
    /// @details 渡した時間の 1 コマを描く。ロゴが組み上がった後も読み込みが続いていれば、雫が落ちて波紋が広がり続ける。
    ///          座標は 1920×1080 の論理座標で持ち、窓の大きさに合わせて拡大する。
    class EngineLogoScreen {
    public:
        /// @brief ロゴが組み上がり、見せ終わる時刻（秒）
        static constexpr double kAssembledSeconds = 4.9;

        /// @brief 1 コマの状態
        struct Frame {
            double time = 0.0;        ///< 始まってからの時間（秒）
            double loadingTime = 0.0; ///< 読み込みが続いていた最後の時刻（秒。過ぎたら新しい雫を落とさない）
            float progress = 0.0f;    ///< 読み込みの進み具合（0〜1）
            float brightness = 1.0f;  ///< 絵の明るさ（0 で真っ黒）
            float coverage = 1.0f;    ///< 窓の不透明度（1 より小さいと黒が透けて、後ろの窓が見える）
        };

        /// @brief 描く物を用意する
        /// @param fontFile ロゴとメーターの字体のファイル
        /// @param credit   右下に出す、表示の要る技術の名前（空なら出さない）
        /// @return 描けなければ false
        bool Initialize(HWND hwnd, uint32_t width, uint32_t height, const std::filesystem::path& fontFile, std::wstring credit);

        /// @brief 1 コマを描いて画面へ出す
        /// @return 描けなくなっていれば false
        bool Render(const Frame& frame);

    private:
        /// @brief 「COREENGINE」の 1 文字（水面の線で上下に分けた形）
        struct Letter {
            Microsoft::WRL::ComPtr<ID2D1Geometry> top;
            Microsoft::WRL::ComPtr<ID2D1Geometry> bottom;
            float x = 0.0f;        ///< 文字の左端
            float width = 0.0f;
            float riseTime = 0.0f; ///< 水面から上がり始める時刻
        };

        /// @brief 論理座標から画素への対応と、画面に見えている論理座標の範囲を決める
        void SetUpView(uint32_t width, uint32_t height);

        /// @brief 輪の座標の x を論理座標にする
        float MarkX(float x) const;

        bool CreateBrushes();
        bool CreateMark();
        void CreateWord(const std::filesystem::path& fontFile);
        bool CreateLayers();

        void DrawBackground(float time);
        void DrawFlatRings(float age, float mainOpacity, float subOpacity, float scale);
        void DrawLogo(const D2D1::Matrix3x2F& view, float time);
        void DrawWaterRings(const D2D1::Matrix3x2F& view, float time);
        void DrawMark(const D2D1::Matrix3x2F& view, float time);
        void DrawLetterTops(const D2D1::Matrix3x2F& view, float time);
        void DrawLetterBottoms(const D2D1::Matrix3x2F& view, float time);
        void DrawReflection(float time, float waveHeight);
        void DrawWaterLines(float time);
        void DrawLights(float time, float idleImpact);
        void DrawMeter(float time, float progress);
        void DrawGrain(float opacity);

        /// @brief ロゴを小さく描いてぼかした絵を作る
        void UpdateGlow(float time);

        void Fill(ID2D1Geometry* geometry, const D2D1::Matrix3x2F& transform, D2D1_COLOR_F color, float opacity = 1.0f);

        /// @brief clip を clipOffset だけずらした形の内側だけ、geometry を塗る
        void FillInside(ID2D1Geometry* clip, D2D1_POINT_2F clipOffset, ID2D1Geometry* geometry, D2D1_POINT_2F offset,
                        const D2D1::Matrix3x2F& transform, D2D1_COLOR_F color, float opacity);

        /// @brief 中心ほど明るい丸い光
        void DrawSpot(ID2D1Brush* light, float x, float y, float radius, float opacity);

        /// @brief 上から落ちてくる雫（start に現れ、hit に水面へ着く）
        void DrawDrop(float time, float start, float hit);

        /// @brief left から right まで、高さが heightAt(x) の線
        template <class HeightAt>
        void DrawCurve(float left, float right, HeightAt&& heightAt, ID2D1Brush* brush, float width, ID2D1StrokeStyle* style);

        /// @brief 1 行の英数字（left から右へ並べる。alignRight なら left が右端になる）
        void DrawLabel(std::wstring_view text, float left, float baseline, float size, float spacing, D2D1_COLOR_F color, float opacity,
                       bool alignRight);

        CompositionCanvas canvas_;
        ID2D1DeviceContext* context_ = nullptr; ///< canvas_ の描く道具

        D2D1::Matrix3x2F view_;
        float scale_ = 1.0f;
        float viewLeft_ = 0.0f;
        float viewRight_ = 0.0f;
        float viewTop_ = 0.0f;
        float viewBottom_ = 0.0f;
        uint32_t width_ = 0;
        uint32_t height_ = 0;

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solid_;
        Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> background_;
        Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> sparkLight_;
        Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> whiteLight_;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> dropBrush_;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> meterBrush_;
        Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> grain_;
        Microsoft::WRL::ComPtr<ID2D1StrokeStyle> smoothStroke_;
        Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;

        Microsoft::WRL::ComPtr<ID2D1PathGeometry> markTop_;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> markBottom_;
        Microsoft::WRL::ComPtr<IDWriteFontFace> fontFace_;
        std::vector<Letter> letters_;
        float markLeft_ = 0.0f;
        float wordLeft_ = 0.0f;
        float wordRight_ = 0.0f;

        Microsoft::WRL::ComPtr<ID2D1Bitmap1> glowSource_;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> glow_;
        Microsoft::WRL::ComPtr<ID2D1Effect> blur_;
        bool isGlowSettled_ = false; ///< ロゴが動かなくなった後の光を作り終えたか
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> reflection_;
        D2D1_POINT_2F reflectionOrigin_{}; ///< reflection_ の左上の画素の位置

        std::wstring credit_;
    };
}
