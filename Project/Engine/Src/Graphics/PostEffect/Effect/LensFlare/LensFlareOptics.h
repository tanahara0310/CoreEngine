#pragma once

#include <array>
#include <cstdint>


namespace CoreEngine
{
/// @brief 実レンズの設計値で光線を追い、太陽のゴーストを「センサーの位置 → 各面を通る高さ」の一次式で表す
/// @details レンズはダブルガウス 50mm F2。画面は幅 36mm のセンサーとして扱い、太陽の像が画面の太陽の位置に来る向きから光を入れる。
///          ゴーストは 2 枚の面で 1 回ずつ反射した光の道ごとに 1 つ。色（R・G・B）ごとに屈折率を変えて追う。
class LensFlareOptics {
public:
    static constexpr int kChannelCount = 3;        ///< 色の数（R・G・B）
    static constexpr int kMaxConstraints = 4;      ///< 1 つのゴーストの形を決める縁の数
    static constexpr int kMaxGhosts = 24;          ///< 描くゴーストの最大数
    static constexpr float kSensorWidthMm = 36.0f; ///< 画面の幅に当てるセンサーの幅 [mm]

    /// @brief 絞り
    struct Aperture {
        float fNumber = 8.0f;    ///< F 値
        int blades = 5;          ///< 羽根の枚数
        float rotation = 0.0f;   ///< 回転 [rad]
        float roundness = 0.3f;  ///< 羽根の丸み（0 = 直線の多角形、1 = 円）
    };

    /// @brief ゴーストの縁 1 つ。センサーの位置 x [mm] に対して u = M x + offset の大きさが 1 を超える所が外
    struct Constraint {
        float m[4] = {};          ///< 2x2 の行列（行の順）
        float offset[2] = {};     ///< 定数の項
        bool polygon = false;     ///< true = 絞りの多角形、false = レンズの縁の円
    };

    /// @brief 1 つのゴースト
    struct Ghost {
        float center[2] = {};                 ///< 外接円の中心（センサーの mm）
        float radius = 0.0f;                  ///< 外接円の半径 [mm]
        int constraintCount = 0;              ///< 縁の数
        int frontSurface = 0;                 ///< 先に反射する面
        int backSurface = 0;                  ///< 後で反射する面
        float intensity[kChannelCount] = {};  ///< 見えている太陽の明るさに掛ける倍率
        float blur[3] = {};                   ///< 縁のぼけ（太陽の円と収差の広がりが写る楕円の半径の 2 乗の行列 xx・xy・yy）[mm^2]
        Constraint constraints[kChannelCount][kMaxConstraints]; ///< 色ごとの縁
    };

    /// @brief 組み立ての入力
    struct Input {
        Aperture aperture;              ///< 絞り
        float sunSensor[2] = {};        ///< 太陽の像の位置（センサーの mm。x は右、y は上）
        float sunAngularRadius = 0.0f;  ///< 太陽の視半径 [rad]
        float sensorHeight = 20.25f;    ///< センサーの高さ [mm]（画面の外のゴーストを外すのに使う）
    };

    LensFlareOptics();

    /// @brief 焦点距離 [mm]
    float FocalLength() const { return static_cast<float>(focalLength_); }

    /// @brief 太陽の位置と絞りからゴーストを求める
    /// @param input  入力
    /// @param ghosts 書き先（明るい順に並べる）
    /// @return 書いたゴーストの数
    int Build(const Input& input, std::array<Ghost, kMaxGhosts>& ghosts) const;

    /// @brief 絞りの多角形の面積（外接円の半径を 1 とした値）
    static float ApertureArea(int blades, float roundness);

    static constexpr int kMaxPathSteps = 32;   ///< 1 本の光の道が通る面の数の上限
    static constexpr int kSurfaceCount = 11;   ///< レンズの面の数（絞りを含む）
    static constexpr int kSpectrumCount = 16;  ///< 反射率を平均する波長の数

    /// @brief 光の道の 1 段の扱い
    enum class StepMode : uint8_t { Forward, Backward, ReflectFront, ReflectBack, Stop };

    /// @brief 光の道の 1 段
    struct PathStep {
        uint8_t surface = 0;
        StepMode mode = StepMode::Forward;
    };

    /// @brief 光の道
    struct LensPath {
        std::array<PathStep, kMaxPathSteps> steps{};
        int stepCount = 0;
        int firstStop = -1;        ///< 初めて絞りを通る段
        int frontSurface = -1;     ///< 先に反射する面（後ろ側の面）
        int backSurface = -1;      ///< 後で反射する面（前側の面）
        bool sharesDirectStop = false; ///< 初めて絞りを通るまでが、反射しない光と同じ道か
    };

private:
    struct Vec2d { double x = 0.0; double y = 0.0; };
    struct Mat2d { double a = 0.0, b = 0.0, c = 0.0, d = 0.0; }; // [[a, b], [c, d]]
    struct Ray { double px = 0.0, py = 0.0, pz = 0.0, dx = 0.0, dy = 0.0, dz = 1.0; };

    /// @brief 1 本の光を追う。光は z = 0 の面を (gx, gy) で通り、向きの傾きは (ux, uy)
    /// @param lastStep この段まで追って止める（-1 なら最後まで）
    /// @param hits     各段で面に当たった位置の書き先（nullptr なら書かない）
    /// @param reflectCos 2 回の反射で入った角度の cos の書き先（nullptr なら書かない）
    /// @return 面に当たらない・屈折できないときは false
    bool TraceRay(const LensPath& path, int channel, double gx, double gy, double ux, double uy,
                  int lastStep, Vec2d* hits, double* reflectCos, Ray& end) const;

    /// @brief 光を最後まで追い、センサーに当たる位置を求める
    bool Trace(const LensPath& path, int channel, double gx, double gy, double ux, double uy,
               Vec2d* hits, double* reflectCos, Vec2d& sensor) const;

    /// @brief 初めて絞りを通る位置が絞りの中心になる入り口の位置を求める
    bool SolveStopCenter(const LensPath& path, int channel, double ux, double uy, Vec2d& g, Mat2d& jacobian) const;

    /// @brief 面の反射率（波長ごと・入る角度で引く）
    double Reflectance(int surface, int side, int spectrum, double cosIncidence) const;

    double IorBefore(int channel, int surface) const { return surface == 0 ? 1.0 : ior_[channel][surface - 1]; }

private:
    static constexpr int kAngleBins = 46;

    std::array<double, kSurfaceCount> surfaceZ_{};
    /// 面の後ろの媒質の屈折率 [色（最後は d 線）][面]
    std::array<std::array<double, kSurfaceCount>, kChannelCount + 1> ior_{};
    /// 反射率の表 [面][側（0 = 前から当たる、1 = 後ろから当たる）][波長][角度]
    std::array<std::array<std::array<std::array<float, kAngleBins>, kSpectrumCount>, 2>, kSurfaceCount> reflectance_{};
    /// 波長ごとの色の重み（色ごとに和が 1）
    std::array<std::array<double, kSpectrumCount>, kChannelCount> spectrumWeight_{};

    LensPath directPath_{};
    std::array<LensPath, 45> ghostPaths_{};
    /// 光の道ごとの強さ（いちばん強い道を 1 とした値）
    std::array<double, 45> pathStrength_{};
    int ghostPathCount_ = 0;

    double sensorZ_ = 0.0;
    double focalLength_ = 50.0;
};
}
