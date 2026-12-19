#include "pch.h"
#include "LensFlareOptics.h"
#include <algorithm>
#include <cmath>
#include <complex>


namespace CoreEngine
{
    namespace
    {
        /// 反射止めの膜
        enum class Coating : uint8_t { None, Stop, Green, Magenta, Amber, Blue };

        /// レンズの面 1 枚
        struct SurfaceSpec {
            double radius;     ///< 曲率半径 [mm]（0 は平面）
            double thickness;  ///< 次の面までの距離 [mm]
            double nd;         ///< 次の面までの媒質の屈折率（d 線）
            double abbe;       ///< 次の面までの媒質のアッベ数（0 は空気）
            double diameter;   ///< 有効径 [mm]
            Coating coating;   ///< 膜
        };

        /// ダブルガウス 50mm F2
        constexpr SurfaceSpec kLens[LensFlareOptics::kSurfaceCount] = {
            {  29.475, 3.76,  1.670, 47.2, 25.2, Coating::Green },
            {  84.83,  0.12,  1.0,   0.0,  25.2, Coating::Green },
            {  19.275, 4.025, 1.670, 47.2, 23.0, Coating::Magenta },
            {  40.77,  3.275, 1.699, 30.1, 23.0, Coating::None },
            {  12.75,  5.705, 1.0,   0.0,  18.0, Coating::Green },
            {   0.0,   4.5,   1.0,   0.0,  17.1, Coating::Stop },
            { -14.495, 1.18,  1.603, 38.0, 17.0, Coating::Amber },
            {  40.77,  6.065, 1.658, 50.9, 20.0, Coating::None },
            { -20.385, 0.19,  1.0,   0.0,  20.0, Coating::Green },
            { 437.065, 3.22,  1.717, 47.9, 20.0, Coating::Blue },
            { -39.73,  0.0,   1.0,   0.0,  20.0, Coating::Green },
        };
        constexpr int kStopSurface = 5;

        /// 色ごとに光線を追う波長 [µm]（R・G・B と、焦点を決める d 線）
        constexpr double kTraceWavelength[LensFlareOptics::kChannelCount + 1] = { 0.610, 0.545, 0.465, 0.5876 };
        constexpr int kFocusChannel = LensFlareOptics::kChannelCount;

        /// 反射率を平均する波長の範囲 [nm]
        constexpr double kSpectrumMinNm = 400.0;
        constexpr double kSpectrumMaxNm = 700.0;

        /// 光を入れ始める位置（最初の面の頂点を 0 とした z）
        constexpr double kEntranceZ = -5.0;
        constexpr double kPi = 3.14159265358979323846;

        /// 入り口の位置を振った点での一次式からのずれを、光の束の縁でのずれへ直す倍率
        constexpr double kCornerSpreadScale = 2.0; ///< 斜めの点（束の半径の 0.7 倍の所）
        constexpr double kAxisSpreadScale = 3.2;   ///< 軸の上の点（束の半径の 0.5 倍の所）

        /// 追う光の道の強さの下限（いちばん強い道に対する、垂直に当たったときの反射率の積の比）
        constexpr double kMinPathStrength = 0.005;

        /// 絞りの中心を探すときに止める、中心からのずれ [mm]
        constexpr double kStopCenterTolerance = 1e-5;

        /// アッベ数からコーシーの式で屈折率を求める
        double Ior(double nd, double abbe, double lambdaUm)
        {
            if (abbe <= 0.0) {
                return nd;
            }
            constexpr double lf = 0.4861;
            constexpr double lc = 0.6563;
            constexpr double ld = 0.5876;
            const double b = (nd - 1.0) / abbe / (1.0 / (lf * lf) - 1.0 / (lc * lc));
            const double a = nd - b / (ld * ld);
            return a + b / (lambdaUm * lambdaUm);
        }

        /// 膜の 1 層
        struct Layer {
            double n = 1.0;            ///< 屈折率
            double thicknessNm = 0.0;  ///< 物理的な厚さ [nm]
        };

        /// 膜（空気側から順の層）
        struct CoatingLayers {
            Layer layers[2];
            int count = 0;
        };

        constexpr Layer QuarterWave(double n, double lambdaNm) { return { n, lambdaNm / (4.0 * n) }; }
        constexpr Layer HalfWave(double n, double lambdaNm) { return { n, lambdaNm / (2.0 * n) }; }

        CoatingLayers GetCoatingLayers(Coating coating)
        {
            switch (coating) {
            case Coating::Green:   return { { QuarterWave(1.38, 520.0), HalfWave(2.05, 520.0) }, 2 };
            case Coating::Magenta: return { { QuarterWave(1.38, 550.0), {} }, 1 };
            case Coating::Amber:   return { { QuarterWave(1.38, 470.0), {} }, 1 };
            case Coating::Blue:    return { { QuarterWave(1.38, 640.0), {} }, 1 };
            default:               return {};
            }
        }

        /// 膜を重ねた境界の反射率（s と p の平均）
        /// @param sinIncident2 入る側での sin の 2 乗
        double StackReflectance(const Layer* layers, int count, double nSubstrate, double nIncident,
                                double sinIncident2, double lambdaNm)
        {
            using Complex = std::complex<double>;
            const Complex imaginary(0.0, 1.0);
            const Complex cosIncident = std::sqrt(Complex(std::max(1.0 - sinIncident2, 0.0), 0.0));
            const double kx2 = nIncident * nIncident * sinIncident2;
            const Complex cosSubstrate = std::sqrt(Complex(1.0 - kx2 / (nSubstrate * nSubstrate), 0.0));
            const Complex cosIncidentSafe = (std::abs(cosIncident) < 1e-9) ? Complex(1e-9, 0.0) : cosIncident;

            double total = 0.0;
            for (int polarization = 0; polarization < 2; ++polarization) {
                Complex m11 = 1.0;
                Complex m12 = 0.0;
                Complex m21 = 0.0;
                Complex m22 = 1.0;
                for (int i = 0; i < count; ++i) {
                    const double n = layers[i].n;
                    const Complex cosLayer = std::sqrt(Complex(1.0 - kx2 / (n * n), 0.0));
                    const Complex delta = 2.0 * kPi * n * layers[i].thicknessNm * cosLayer / lambdaNm;
                    const Complex eta = (polarization == 0) ? n * cosLayer : n / cosLayer;
                    const Complex c = std::cos(delta);
                    const Complex s = std::sin(delta);
                    const Complex a11 = m11 * c + m12 * (imaginary * eta * s);
                    const Complex a12 = m11 * (imaginary * s / eta) + m12 * c;
                    const Complex a21 = m21 * c + m22 * (imaginary * eta * s);
                    const Complex a22 = m21 * (imaginary * s / eta) + m22 * c;
                    m11 = a11;
                    m12 = a12;
                    m21 = a21;
                    m22 = a22;
                }
                const Complex etaSubstrate = (polarization == 0) ? nSubstrate * cosSubstrate : nSubstrate / cosSubstrate;
                const Complex etaIncident = (polarization == 0) ? nIncident * cosIncident : nIncident / cosIncidentSafe;
                const Complex b = m11 + m12 * etaSubstrate;
                const Complex c = m21 + m22 * etaSubstrate;
                const Complex r = (etaIncident * b - c) / (etaIncident * b + c);
                total += std::norm(r);
            }
            return std::clamp(0.5 * total, 0.0, 1.0);
        }

        /// 面に nIn 側から当たった光の反射率
        double SurfaceReflectance(Coating coating, double nIn, double nOut, double cosIncident, double lambdaNm)
        {
            const double sinIn2 = std::max(1.0 - cosIncident * cosIncident, 0.0);
            const double ratio = nIn / nOut;
            if (ratio * ratio * sinIn2 >= 1.0) {
                return 1.0;
            }
            const CoatingLayers coatingLayers = GetCoatingLayers(coating);
            if (coatingLayers.count > 0) {
                // 膜の反射率は、ガラスの中の角度を空気側の角度に直して空気側から当てて求める
                const double sinAir2 = std::min(nIn * nIn * sinIn2, 0.999999);
                return StackReflectance(coatingLayers.layers, coatingLayers.count,
                    std::max(nIn, nOut), 1.0, sinAir2, lambdaNm);
            }
            return StackReflectance(nullptr, 0, nOut, nIn, sinIn2, lambdaNm);
        }

        double Lobe(double x, double mu, double sigmaLow, double sigmaHigh)
        {
            const double t = (x - mu) / (x < mu ? sigmaLow : sigmaHigh);
            return std::exp(-0.5 * t * t);
        }

        /// 波長を線形 sRGB の重みへ（CIE 1931 の近似式）
        void SpectrumToRgb(double lambdaNm, double rgb[3])
        {
            const double x = 1.056 * Lobe(lambdaNm, 599.8, 37.9, 31.0) + 0.362 * Lobe(lambdaNm, 442.0, 16.0, 26.7)
                           - 0.065 * Lobe(lambdaNm, 501.1, 20.4, 26.2);
            const double y = 0.821 * Lobe(lambdaNm, 568.8, 46.9, 40.5) + 0.286 * Lobe(lambdaNm, 530.9, 16.3, 31.1);
            const double z = 1.217 * Lobe(lambdaNm, 437.0, 11.8, 36.0) + 0.681 * Lobe(lambdaNm, 459.0, 26.0, 13.8);
            rgb[0] = std::max(3.2406 * x - 1.5372 * y - 0.4986 * z, 0.0);
            rgb[1] = std::max(-0.9689 * x + 1.8758 * y + 0.0415 * z, 0.0);
            rgb[2] = std::max(0.0557 * x - 0.2040 * y + 1.0570 * z, 0.0);
        }

        double SpectrumWavelengthNm(int index)
        {
            return kSpectrumMinNm + (kSpectrumMaxNm - kSpectrumMinNm) * static_cast<double>(index)
                 / static_cast<double>(LensFlareOptics::kSpectrumCount - 1);
        }

        LensFlareOptics::LensPath MakeDirectPath()
        {
            LensFlareOptics::LensPath path{};
            for (int k = 0; k < LensFlareOptics::kSurfaceCount; ++k) {
                const auto mode = (k == kStopSurface) ? LensFlareOptics::StepMode::Stop : LensFlareOptics::StepMode::Forward;
                path.steps[path.stepCount++] = { static_cast<uint8_t>(k), mode };
            }
            path.firstStop = kStopSurface;
            path.sharesDirectStop = true;
            return path;
        }

        /// 面 j で前から反射し、面 i で後ろから反射する光の道
        LensFlareOptics::LensPath MakeGhostPath(int i, int j)
        {
            using Mode = LensFlareOptics::StepMode;
            LensFlareOptics::LensPath path{};
            auto push = [&path](int surface, Mode mode) {
                const Mode actual = (surface == kStopSurface) ? Mode::Stop : mode;
                if (actual == Mode::Stop && path.firstStop < 0) {
                    path.firstStop = path.stepCount;
                }
                path.steps[path.stepCount++] = { static_cast<uint8_t>(surface), actual };
            };
            for (int k = 0; k < j; ++k) {
                push(k, Mode::Forward);
            }
            push(j, Mode::ReflectFront);
            for (int k = j - 1; k > i; --k) {
                push(k, Mode::Backward);
            }
            push(i, Mode::ReflectBack);
            for (int k = i + 1; k < LensFlareOptics::kSurfaceCount; ++k) {
                push(k, Mode::Forward);
            }
            path.frontSurface = j;
            path.backSurface = i;
            path.sharesDirectStop = (j > kStopSurface);
            return path;
        }
    }

    // ===== 2x2 の行列 =====
    namespace
    {
        struct Mat2 {
            double a = 0.0, b = 0.0, c = 0.0, d = 0.0; // [[a, b], [c, d]]
        };

        double Determinant(const Mat2& m) { return m.a * m.d - m.b * m.c; }

        Mat2 Multiply(const Mat2& l, const Mat2& r)
        {
            return { l.a * r.a + l.b * r.c, l.a * r.b + l.b * r.d,
                     l.c * r.a + l.d * r.c, l.c * r.b + l.d * r.d };
        }

        Mat2 Scale(const Mat2& m, double s) { return { m.a * s, m.b * s, m.c * s, m.d * s }; }

        bool Inverse(const Mat2& m, Mat2& out)
        {
            const double det = Determinant(m);
            if (std::fabs(det) < 1e-14) {
                return false;
            }
            const double inv = 1.0 / det;
            out = { m.d * inv, -m.b * inv, -m.c * inv, m.a * inv };
            return true;
        }

        void Apply(const Mat2& m, double x, double y, double& outX, double& outY)
        {
            outX = m.a * x + m.b * y;
            outY = m.c * x + m.d * y;
        }

        /// 特異値を回転・伸び・回転へ分ける（M = R(phi) diag(sx, sy) R(theta)。sy は負になりうる）
        struct SingularValues {
            double sx = 0.0, sy = 0.0, theta = 0.0, phi = 0.0;
        };

        SingularValues Decompose(const Mat2& m)
        {
            const double e = (m.a + m.d) * 0.5;
            const double f = (m.a - m.d) * 0.5;
            const double g = (m.c + m.b) * 0.5;
            const double h = (m.c - m.b) * 0.5;
            const double q = std::sqrt(e * e + h * h);
            const double r = std::sqrt(f * f + g * g);
            const double a1 = std::atan2(g, f);
            const double a2 = std::atan2(h, e);
            return { q + r, q - r, (a2 - a1) * 0.5, (a2 + a1) * 0.5 };
        }

        double LargestSingularValue(const Mat2& m)
        {
            const SingularValues sv = Decompose(m);
            return std::max(std::fabs(sv.sx), std::fabs(sv.sy));
        }

        /// 特異値を minSigma 以上へ引き上げる
        Mat2 ClampSingularValues(const Mat2& m, double minSigma)
        {
            SingularValues sv = Decompose(m);
            sv.sx = std::max(sv.sx, minSigma);
            sv.sy = (sv.sy < 0.0 ? -1.0 : 1.0) * std::max(std::fabs(sv.sy), minSigma);
            const double ct = std::cos(sv.theta);
            const double st = std::sin(sv.theta);
            const double cp = std::cos(sv.phi);
            const double sp = std::sin(sv.phi);
            const Mat2 rotPhi{ cp, -sp, sp, cp };
            const Mat2 scaled{ sv.sx * ct, -sv.sx * st, sv.sy * st, sv.sy * ct };
            return Multiply(rotPhi, scaled);
        }
    }

    LensFlareOptics::LensFlareOptics()
    {
        double z = 0.0;
        for (int k = 0; k < kSurfaceCount; ++k) {
            surfaceZ_[k] = z;
            z += kLens[k].thickness;
        }

        for (int ch = 0; ch <= kChannelCount; ++ch) {
            for (int k = 0; k < kSurfaceCount; ++k) {
                ior_[ch][k] = Ior(kLens[k].nd, kLens[k].abbe, kTraceWavelength[ch]);
            }
        }

        // 波長ごとの色の重み
        for (int ch = 0; ch < kChannelCount; ++ch) {
            spectrumWeight_[ch].fill(0.0);
        }
        std::array<double, kChannelCount> weightSum{};
        for (int i = 0; i < kSpectrumCount; ++i) {
            double rgb[3];
            SpectrumToRgb(SpectrumWavelengthNm(i), rgb);
            for (int ch = 0; ch < kChannelCount; ++ch) {
                spectrumWeight_[ch][i] = rgb[ch];
                weightSum[ch] += rgb[ch];
            }
        }
        for (int ch = 0; ch < kChannelCount; ++ch) {
            for (int i = 0; i < kSpectrumCount; ++i) {
                spectrumWeight_[ch][i] /= std::max(weightSum[ch], 1e-12);
            }
        }

        // 反射率の表（面・当たる側・波長・角度）
        for (int k = 0; k < kSurfaceCount; ++k) {
            for (int i = 0; i < kSpectrumCount; ++i) {
                const double lambdaNm = SpectrumWavelengthNm(i);
                const double nAfter = Ior(kLens[k].nd, kLens[k].abbe, lambdaNm * 1e-3);
                const double nBefore = (k == 0) ? 1.0 : Ior(kLens[k - 1].nd, kLens[k - 1].abbe, lambdaNm * 1e-3);
                for (int bin = 0; bin < kAngleBins; ++bin) {
                    const double angle = 0.5 * kPi * static_cast<double>(bin) / static_cast<double>(kAngleBins - 1);
                    const double cosAngle = std::cos(angle);
                    reflectance_[k][0][i][bin] = static_cast<float>(
                        SurfaceReflectance(kLens[k].coating, nBefore, nAfter, cosAngle, lambdaNm));
                    reflectance_[k][1][i][bin] = static_cast<float>(
                        SurfaceReflectance(kLens[k].coating, nAfter, nBefore, cosAngle, lambdaNm));
                }
            }
        }

        directPath_ = MakeDirectPath();
        int reflective[kSurfaceCount];
        int reflectiveCount = 0;
        for (int k = 0; k < kSurfaceCount; ++k) {
            if (k != kStopSurface) {
                reflective[reflectiveCount++] = k;
            }
        }
        ghostPathCount_ = 0;
        for (int a = 0; a < reflectiveCount; ++a) {
            for (int b = a + 1; b < reflectiveCount; ++b) {
                ghostPaths_[ghostPathCount_++] = MakeGhostPath(reflective[a], reflective[b]);
            }
        }

        // 光の道ごとの強さ（垂直に当たったときの 2 回の反射率の積を、いちばん強い道で割った値）
        double strongest = 0.0;
        for (int p = 0; p < ghostPathCount_; ++p) {
            const LensPath& path = ghostPaths_[p];
            double strength = 0.0;
            for (int ch = 0; ch < kChannelCount; ++ch) {
                double sum = 0.0;
                for (int i = 0; i < kSpectrumCount; ++i) {
                    sum += spectrumWeight_[ch][i] * static_cast<double>(reflectance_[path.frontSurface][0][i][0])
                                                  * static_cast<double>(reflectance_[path.backSurface][1][i][0]);
                }
                strength = std::max(strength, sum);
            }
            pathStrength_[p] = strength;
            strongest = std::max(strongest, strength);
        }
        for (int p = 0; p < ghostPathCount_; ++p) {
            pathStrength_[p] /= std::max(strongest, 1e-30);
        }

        // 光軸の近くを通る光で、ピントの合う面と焦点距離を求める
        sensorZ_ = 0.0;
        constexpr double kHeight = 0.05;
        Ray end{};
        if (TraceRay(directPath_, kFocusChannel, kHeight, 0.0, 0.0, 0.0, -1, nullptr, nullptr, end)
            && std::fabs(end.dx) > 1e-12) {
            const double t = -end.px / end.dx;
            sensorZ_ = end.pz + t * end.dz;
            focalLength_ = -kHeight / (end.dx / end.dz);
        }
    }

    double LensFlareOptics::Reflectance(int surface, int side, int spectrum, double cosIncidence) const
    {
        const double angle = std::acos(std::clamp(cosIncidence, 0.0, 1.0));
        const double position = angle / (0.5 * kPi) * static_cast<double>(kAngleBins - 1);
        const int bin = std::clamp(static_cast<int>(position), 0, kAngleBins - 2);
        const double t = std::clamp(position - static_cast<double>(bin), 0.0, 1.0);
        const auto& table = reflectance_[surface][side][spectrum];
        return static_cast<double>(table[bin]) * (1.0 - t) + static_cast<double>(table[bin + 1]) * t;
    }

    bool LensFlareOptics::TraceRay(const LensPath& path, int channel, double gx, double gy, double ux, double uy,
                                   int lastStep, Vec2d* hits, double* reflectCos, Ray& end) const
    {
        const double invLength = 1.0 / std::sqrt(ux * ux + uy * uy + 1.0);
        double dx = ux * invLength;
        double dy = uy * invLength;
        double dz = invLength;
        double px = gx + kEntranceZ * ux;
        double py = gy + kEntranceZ * uy;
        double pz = kEntranceZ;

        const int stepEnd = (lastStep < 0) ? path.stepCount : std::min(lastStep + 1, path.stepCount);
        int reflectIndex = 0;
        for (int s = 0; s < stepEnd; ++s) {
            const PathStep step = path.steps[s];
            const int k = step.surface;
            const SurfaceSpec& spec = kLens[k];
            const double surfaceZ = surfaceZ_[k];

            // 面との交点（球面は頂点の側の交点）
            double t = 0.0;
            double centerZ = 0.0;
            if (spec.radius == 0.0) {
                if (std::fabs(dz) < 1e-12) {
                    return false;
                }
                t = (surfaceZ - pz) / dz;
            } else {
                centerZ = surfaceZ + spec.radius;
                const double ocz = pz - centerZ;
                const double b = px * dx + py * dy + ocz * dz;
                const double c = px * px + py * py + ocz * ocz - spec.radius * spec.radius;
                const double disc = b * b - c;
                if (disc < 0.0) {
                    return false;
                }
                const double root = std::sqrt(disc);
                const double t1 = -b - root;
                const double z1 = pz + t1 * dz;
                t = ((z1 - centerZ) * (-spec.radius) > 0.0) ? t1 : (-b + root);
            }
            if (t <= 1e-6) {
                return false;
            }
            px += t * dx;
            py += t * dy;
            pz += t * dz;
            if (hits) {
                hits[s] = { px, py };
            }
            if (step.mode == StepMode::Stop) {
                continue;
            }

            // 光に向かい合う向きの法線
            double nx = 0.0;
            double ny = 0.0;
            double nz = -1.0;
            if (spec.radius != 0.0) {
                const double invRadius = 1.0 / spec.radius;
                nx = px * invRadius;
                ny = py * invRadius;
                nz = (pz - centerZ) * invRadius;
            }
            double cosIncident = -(nx * dx + ny * dy + nz * dz);
            if (cosIncident < 0.0) {
                nx = -nx;
                ny = -ny;
                nz = -nz;
                cosIncident = -cosIncident;
            }

            if (step.mode == StepMode::Forward || step.mode == StepMode::Backward) {
                const bool forward = (step.mode == StepMode::Forward);
                const double n1 = forward ? IorBefore(channel, k) : ior_[channel][k];
                const double n2 = forward ? ior_[channel][k] : IorBefore(channel, k);
                const double eta = n1 / n2;
                const double kk = 1.0 - eta * eta * (1.0 - cosIncident * cosIncident);
                if (kk < 0.0) {
                    return false;
                }
                const double f = eta * cosIncident - std::sqrt(kk);
                dx = eta * dx + f * nx;
                dy = eta * dy + f * ny;
                dz = eta * dz + f * nz;
            } else {
                if (reflectCos && reflectIndex < 2) {
                    reflectCos[reflectIndex] = cosIncident;
                }
                ++reflectIndex;
                dx += 2.0 * cosIncident * nx;
                dy += 2.0 * cosIncident * ny;
                dz += 2.0 * cosIncident * nz;
            }
        }
        end = { px, py, pz, dx, dy, dz };
        return true;
    }

    bool LensFlareOptics::Trace(const LensPath& path, int channel, double gx, double gy, double ux, double uy,
                                Vec2d* hits, double* reflectCos, Vec2d& sensor) const
    {
        Ray end{};
        if (!TraceRay(path, channel, gx, gy, ux, uy, -1, hits, reflectCos, end) || end.dz <= 1e-9) {
            return false;
        }
        const double t = (sensorZ_ - end.pz) / end.dz;
        sensor = { end.px + t * end.dx, end.py + t * end.dy };
        return true;
    }

    bool LensFlareOptics::SolveStopCenter(const LensPath& path, int channel, double ux, double uy,
                                          Vec2d& g, Mat2d& jacobian) const
    {
        constexpr double kStep = 1e-4;
        constexpr double kMaxMove = 4.0;
        const int stopStep = path.firstStop;
        Vec2d hits[kMaxPathSteps];
        Ray end{};
        for (int iteration = 0; iteration < 12; ++iteration) {
            if (!TraceRay(path, channel, g.x, g.y, ux, uy, stopStep, hits, nullptr, end)) {
                return false;
            }
            const Vec2d s0 = hits[stopStep];
            if (!TraceRay(path, channel, g.x + kStep, g.y, ux, uy, stopStep, hits, nullptr, end)) {
                return false;
            }
            const Vec2d sx = hits[stopStep];
            if (!TraceRay(path, channel, g.x, g.y + kStep, ux, uy, stopStep, hits, nullptr, end)) {
                return false;
            }
            const Vec2d sy = hits[stopStep];
            jacobian = { (sx.x - s0.x) / kStep, (sy.x - s0.x) / kStep,
                         (sx.y - s0.y) / kStep, (sy.y - s0.y) / kStep };
            if (s0.x * s0.x + s0.y * s0.y < kStopCenterTolerance * kStopCenterTolerance) {
                return true;
            }
            const double det = jacobian.a * jacobian.d - jacobian.b * jacobian.c;
            if (std::fabs(det) < 1e-12) {
                return false;
            }
            double moveX = -(jacobian.d * s0.x - jacobian.b * s0.y) / det;
            double moveY = -(-jacobian.c * s0.x + jacobian.a * s0.y) / det;
            const double move = std::sqrt(moveX * moveX + moveY * moveY);
            if (move > kMaxMove) {
                moveX *= kMaxMove / move;
                moveY *= kMaxMove / move;
            }
            g.x += moveX;
            g.y += moveY;
            if (move < 1e-9) {
                return true;
            }
        }
        return true;
    }

    float LensFlareOptics::ApertureArea(int blades, float roundness)
    {
        const int n = std::max(blades, 3);
        const double rho = std::clamp(static_cast<double>(roundness), 0.0, 1.0);
        const double segment = 2.0 * kPi / static_cast<double>(n);
        const double cosHalf = std::cos(kPi / static_cast<double>(n));
        constexpr int kSamples = 720;
        double area = 0.0;
        for (int i = 0; i < kSamples; ++i) {
            const double phi = 2.0 * kPi * (static_cast<double>(i) + 0.5) / static_cast<double>(kSamples);
            const double a = std::fmod(phi, segment) - 0.5 * segment;
            const double edge = cosHalf / std::cos(a);
            const double r = edge + rho * (1.0 - edge);
            area += 0.5 * r * r;
        }
        return static_cast<float>(area * 2.0 * kPi / static_cast<double>(kSamples));
    }

    int LensFlareOptics::Build(const Input& input, std::array<Ghost, kMaxGhosts>& ghosts) const
    {
        const Aperture& aperture = input.aperture;
        const double stopRadius = kLens[kStopSurface].diameter * 0.5 * 2.0
                                / std::max(static_cast<double>(aperture.fNumber), 2.0);
        const int blades = std::clamp(aperture.blades, 3, 16);
        const double roundness = std::clamp(static_cast<double>(aperture.roundness), 0.0, 1.0);
        const double cosHalf = std::cos(kPi / static_cast<double>(blades));
        const double inscribed = cosHalf + roundness * (1.0 - cosHalf);
        const double tanSun = std::tan(std::max(static_cast<double>(input.sunAngularRadius), 1e-5));

        // 反射しない光の像が太陽の位置に来る向きを、絞りの中心を通る光で合わせる
        const double sunX = input.sunSensor[0];
        const double sunY = input.sunSensor[1];
        double ux = sunX / focalLength_;
        double uy = sunY / focalLength_;
        Vec2d chiefG{ -20.0 * ux, -20.0 * uy };
        Mat2d chiefJ{};
        for (int iteration = 0; iteration < 6; ++iteration) {
            Vec2d image{};
            if (!SolveStopCenter(directPath_, 1, ux, uy, chiefG, chiefJ)
                || !Trace(directPath_, 1, chiefG.x, chiefG.y, ux, uy, nullptr, nullptr, image)) {
                return 0;
            }
            const double errorX = sunX - image.x;
            const double errorY = sunY - image.y;
            ux += errorX / focalLength_;
            uy += errorY / focalLength_;
            if (errorX * errorX + errorY * errorY < 1e-12) {
                break;
            }
        }

        std::array<Vec2d, kChannelCount> channelChiefG{};
        std::array<Mat2d, kChannelCount> channelChiefJ{};
        for (int ch = 0; ch < kChannelCount; ++ch) {
            channelChiefG[ch] = chiefG;
            if (!SolveStopCenter(directPath_, ch, ux, uy, channelChiefG[ch], channelChiefJ[ch])) {
                return 0;
            }
        }

        // 反射しない光が通る入り口の面積と、太陽の像の面積
        const Mat2d& greenJ = channelChiefJ[1];
        const double directDet = std::fabs(greenJ.a * greenJ.d - greenJ.b * greenJ.c);
        if (directDet < 1e-12) {
            return 0;
        }
        const double directArea = static_cast<double>(ApertureArea(blades, static_cast<float>(roundness)))
                                * stopRadius * stopRadius / directDet;
        const double sunImageRadius = focalLength_ * tanSun;
        const double sunImageArea = kPi * sunImageRadius * sunImageRadius;

        const double halfWidth = 0.5 * kSensorWidthMm;
        const double halfHeight = 0.5 * std::max(static_cast<double>(input.sensorHeight), 1.0);

        struct Candidate {
            Ghost ghost;
            double peak = 0.0;
        };
        std::array<Candidate, 45> candidates{};
        int candidateCount = 0;

        constexpr int kChannelOrder[kChannelCount] = { 1, 0, 2 };
        Vec2d hitsCenter[kMaxPathSteps];
        Vec2d hitsPX[kMaxPathSteps];
        Vec2d hitsMX[kMaxPathSteps];
        Vec2d hitsPY[kMaxPathSteps];
        Vec2d hitsMY[kMaxPathSteps];
        Vec2d hitsU[kMaxPathSteps];
        Vec2d hitsV[kMaxPathSteps];

        for (int p = 0; p < ghostPathCount_; ++p) {
            if (pathStrength_[p] < kMinPathStrength) {
                continue;
            }
            const LensPath& path = ghostPaths_[p];
            const int stopStep = path.firstStop;

            Candidate candidate{};
            Ghost& ghost = candidate.ghost;
            int chosen[kMaxConstraints] = {};
            int chosenCount = 0;
            double aberrationSpread = 0.0;
            double sunBlur = 0.0;
            Mat2 sunMotion{};
            Vec2d greenG0{};
            std::array<Vec2d, kChannelCount> channelCenter{};
            std::array<double, kChannelCount> channelRadius{};
            bool valid = true;

            for (int order = 0; order < kChannelCount && valid; ++order) {
                const int ch = kChannelOrder[order];

                // 初めて絞りを通る位置が中心になる光
                Vec2d g0 = channelChiefG[ch];
                Mat2d stopJ = channelChiefJ[ch];
                if (!path.sharesDirectStop) {
                    if (ch != 1) {
                        g0 = greenG0;
                    }
                    if (!SolveStopCenter(path, ch, ux, uy, g0, stopJ)) {
                        valid = false;
                        break;
                    }
                }
                if (ch == 1) {
                    greenG0 = g0;
                }
                const double stopDet = std::fabs(stopJ.a * stopJ.d - stopJ.b * stopJ.c);
                if (stopDet < 1e-12) {
                    valid = false;
                    break;
                }
                const double beamRadius = stopRadius / std::sqrt(stopDet);

                double reflectCos[2] = { 1.0, 1.0 };
                Vec2d x0{};
                if (!Trace(path, ch, g0.x, g0.y, ux, uy, hitsCenter, reflectCos, x0)) {
                    valid = false;
                    break;
                }

                // 入り口の位置を前後に振り、センサーと各面の位置の一次式を作る
                double delta = 0.5 * beamRadius;
                Vec2d xPX{}, xMX{}, xPY{}, xMY{};
                bool differenced = false;
                for (int attempt = 0; attempt < 5 && !differenced; ++attempt) {
                    differenced = Trace(path, ch, g0.x + delta, g0.y, ux, uy, hitsPX, nullptr, xPX)
                               && Trace(path, ch, g0.x - delta, g0.y, ux, uy, hitsMX, nullptr, xMX)
                               && Trace(path, ch, g0.x, g0.y + delta, ux, uy, hitsPY, nullptr, xPY)
                               && Trace(path, ch, g0.x, g0.y - delta, ux, uy, hitsMY, nullptr, xMY);
                    if (!differenced) {
                        delta *= 0.5;
                    }
                }
                if (!differenced) {
                    valid = false;
                    break;
                }
                const double invSpan = 1.0 / (2.0 * delta);
                const Mat2 toSensor{ (xPX.x - xMX.x) * invSpan, (xPY.x - xMY.x) * invSpan,
                                     (xPX.y - xMX.y) * invSpan, (xPY.y - xMY.y) * invSpan };
                auto surfaceMap = [&](int s) {
                    return Mat2{ (hitsPX[s].x - hitsMX[s].x) * invSpan, (hitsPY[s].x - hitsMY[s].x) * invSpan,
                                 (hitsPX[s].y - hitsMX[s].y) * invSpan, (hitsPY[s].y - hitsMY[s].y) * invSpan };
                };
                const Mat2 stopMap = surfaceMap(stopStep);
                Mat2 stopMapInv{};
                if (!Inverse(stopMap, stopMapInv)) {
                    valid = false;
                    break;
                }

                if (ch == 1) {
                    // 太陽の大きさで縁がぼける幅（絞りの位置を止めたまま、向きを変えたときの像の動き）
                    constexpr double kAngleStep = 1e-4;
                    Vec2d xU{}, xV{};
                    if (!Trace(path, ch, g0.x, g0.y, ux + kAngleStep, uy, hitsU, nullptr, xU)
                        || !Trace(path, ch, g0.x, g0.y, ux, uy + kAngleStep, hitsV, nullptr, xV)) {
                        valid = false;
                        break;
                    }
                    const Mat2 sensorPerStop = Multiply(toSensor, stopMapInv);
                    double shiftUX = 0.0, shiftUY = 0.0, shiftVX = 0.0, shiftVY = 0.0;
                    Apply(sensorPerStop, (hitsU[stopStep].x - hitsCenter[stopStep].x) / kAngleStep,
                          (hitsU[stopStep].y - hitsCenter[stopStep].y) / kAngleStep, shiftUX, shiftUY);
                    Apply(sensorPerStop, (hitsV[stopStep].x - hitsCenter[stopStep].x) / kAngleStep,
                          (hitsV[stopStep].y - hitsCenter[stopStep].y) / kAngleStep, shiftVX, shiftVY);
                    const Mat2 imageMotion{ (xU.x - x0.x) / kAngleStep - shiftUX, (xV.x - x0.x) / kAngleStep - shiftVX,
                                            (xU.y - x0.y) / kAngleStep - shiftUY, (xV.y - x0.y) / kAngleStep - shiftVY };
                    sunMotion = Scale(imageMotion, tanSun);
                    sunBlur = LargestSingularValue(sunMotion);

                    // 斜めの 4 点で一次式からのずれ（収差の広がり）を測る
                    double residual2 = 0.0;
                    int residualCount = 0;
                    for (int corner = 0; corner < 4; ++corner) {
                        const double sx = (corner & 1) ? delta : -delta;
                        const double sy = (corner & 2) ? delta : -delta;
                        Vec2d actual{};
                        if (!Trace(path, ch, g0.x + sx, g0.y + sy, ux, uy, nullptr, nullptr, actual)) {
                            continue;
                        }
                        double predictedX = 0.0, predictedY = 0.0;
                        Apply(toSensor, sx, sy, predictedX, predictedY);
                        const double rx = actual.x - (x0.x + predictedX);
                        const double ry = actual.y - (x0.y + predictedY);
                        residual2 += rx * rx + ry * ry;
                        ++residualCount;
                    }
                    const double axisX = 0.5 * (xPX.x + xMX.x) - x0.x;
                    const double axisY = 0.5 * (xPX.y + xMX.y) - x0.y;
                    const double axisU = 0.5 * (xPY.x + xMY.x) - x0.x;
                    const double axisV = 0.5 * (xPY.y + xMY.y) - x0.y;
                    const double cornerSpread = (residualCount > 0)
                        ? kCornerSpreadScale * std::sqrt(residual2 / static_cast<double>(residualCount)) : 0.0;
                    const double axisSpread = kAxisSpreadScale
                        * std::sqrt(0.5 * (axisX * axisX + axisY * axisY + axisU * axisU + axisV * axisV));
                    aberrationSpread = std::sqrt(cornerSpread * cornerSpread + axisSpread * axisSpread);
                }

                // 光の束がほぼ 1 点に集まるほど、収差の広がりで縁がぼける
                const SingularValues focus = Decompose(toSensor);
                const double focusFootprint = std::min(std::fabs(focus.sx), std::fabs(focus.sy)) * beamRadius;
                const double focusBlur = aberrationSpread * aberrationSpread / (aberrationSpread + focusFootprint + 1e-9);
                if (ch == 1) {
                    ghost.blur[0] = static_cast<float>(sunMotion.a * sunMotion.a + sunMotion.b * sunMotion.b + focusBlur * focusBlur);
                    ghost.blur[1] = static_cast<float>(sunMotion.a * sunMotion.c + sunMotion.b * sunMotion.d);
                    ghost.blur[2] = static_cast<float>(sunMotion.c * sunMotion.c + sunMotion.d * sunMotion.d + focusBlur * focusBlur);
                }

                // 1 点に集まるゴーストは、太陽の像と収差の広がりより小さくしない
                const double minFootprint = std::max(0.5 * sunBlur, focusBlur);
                const Mat2 sensorMap = ClampSingularValues(toSensor, minFootprint / std::max(beamRadius, 1e-6));
                const double sensorDet = std::fabs(Determinant(sensorMap));
                Mat2 sensorMapInv{};
                if (sensorDet < 1e-14 || !Inverse(sensorMap, sensorMapInv)) {
                    valid = false;
                    break;
                }

                // 形を決める縁を、光の束をいちばん大きく欠く順に選ぶ
                auto limitOf = [&](int s) {
                    return (path.steps[s].mode == StepMode::Stop) ? stopRadius : kLens[path.steps[s].surface].diameter * 0.5;
                };
                if (ch == 1) {
                    struct Cut {
                        int step = 0;
                        double amount = 0.0;
                    };
                    Cut cuts[kMaxPathSteps];
                    int cutCount = 0;
                    for (int s = 0; s < path.stepCount; ++s) {
                        if (s == stopStep) {
                            continue;
                        }
                        const double limit = limitOf(s);
                        const Mat2 footprint = Scale(Multiply(surfaceMap(s), stopMapInv), stopRadius / limit);
                        const double centerDistance = std::sqrt(hitsCenter[s].x * hitsCenter[s].x
                                                              + hitsCenter[s].y * hitsCenter[s].y) / limit;
                        const double spread = LargestSingularValue(footprint);
                        if (centerDistance - spread > 1.0) {
                            valid = false;
                            break;
                        }
                        const double inner = (path.steps[s].mode == StepMode::Stop) ? inscribed : 1.0;
                        const double amount = centerDistance + spread - inner;
                        if (amount > 0.0) {
                            cuts[cutCount++] = { s, amount };
                        }
                    }
                    if (!valid) {
                        break;
                    }
                    std::sort(cuts, cuts + cutCount, [](const Cut& l, const Cut& r) { return l.amount > r.amount; });
                    chosen[chosenCount++] = stopStep;
                    for (int i = 0; i < cutCount && chosenCount < kMaxConstraints; ++i) {
                        chosen[chosenCount++] = cuts[i].step;
                    }
                    ghost.constraintCount = chosenCount;
                }

                for (int c = 0; c < chosenCount; ++c) {
                    const int s = chosen[c];
                    const double invLimit = 1.0 / limitOf(s);
                    const Mat2 perSensor = Multiply(surfaceMap(s), sensorMapInv);
                    double baseX = 0.0, baseY = 0.0;
                    Apply(perSensor, x0.x, x0.y, baseX, baseY);
                    Constraint& constraint = ghost.constraints[ch][c];
                    constraint.m[0] = static_cast<float>(perSensor.a * invLimit);
                    constraint.m[1] = static_cast<float>(perSensor.b * invLimit);
                    constraint.m[2] = static_cast<float>(perSensor.c * invLimit);
                    constraint.m[3] = static_cast<float>(perSensor.d * invLimit);
                    constraint.offset[0] = static_cast<float>((hitsCenter[s].x - baseX) * invLimit);
                    constraint.offset[1] = static_cast<float>((hitsCenter[s].y - baseY) * invLimit);
                    constraint.polygon = (path.steps[s].mode == StepMode::Stop);
                }

                // 2 回の反射の反射率を、この色の波長の重みで平均する
                double reflectance = 0.0;
                for (int i = 0; i < kSpectrumCount; ++i) {
                    const double weight = spectrumWeight_[ch][i];
                    if (weight <= 0.0) {
                        continue;
                    }
                    reflectance += weight * Reflectance(path.frontSurface, 0, i, reflectCos[0])
                                          * Reflectance(path.backSurface, 1, i, reflectCos[1]);
                }
                const double intensity = reflectance * sunImageArea / (sensorDet * directArea);
                ghost.intensity[ch] = static_cast<float>(intensity);
                candidate.peak = std::max(candidate.peak, intensity);

                // 絞りの縁の像を囲む円
                const Mat2 stopToSensor = Multiply(sensorMap, stopMapInv);
                double offsetX = 0.0, offsetY = 0.0;
                Apply(stopToSensor, hitsCenter[stopStep].x, hitsCenter[stopStep].y, offsetX, offsetY);
                channelCenter[ch] = { x0.x - offsetX, x0.y - offsetY };
                channelRadius[ch] = LargestSingularValue(stopToSensor) * stopRadius;
            }
            if (!valid) {
                continue;
            }

            const Vec2d center = channelCenter[1];
            double radius = 0.0;
            for (int ch = 0; ch < kChannelCount; ++ch) {
                const double dx = channelCenter[ch].x - center.x;
                const double dy = channelCenter[ch].y - center.y;
                radius = std::max(radius, std::sqrt(dx * dx + dy * dy) + channelRadius[ch]);
            }
            // ぼけの楕円のいちばん長い半径の分だけ広げる
            const double blurMean = 0.5 * (ghost.blur[0] + ghost.blur[2]);
            const double blurDiff = 0.5 * (ghost.blur[0] - ghost.blur[2]);
            const double blurLargest = blurMean + std::sqrt(blurDiff * blurDiff + static_cast<double>(ghost.blur[1]) * ghost.blur[1]);
            radius += 1.5 * std::sqrt(std::max(blurLargest, 0.0));

            // 画面にかからないものは外す
            const double outsideX = std::max(std::fabs(center.x) - halfWidth, 0.0);
            const double outsideY = std::max(std::fabs(center.y) - halfHeight, 0.0);
            if (outsideX * outsideX + outsideY * outsideY > radius * radius) {
                continue;
            }

            ghost.frontSurface = path.frontSurface;
            ghost.backSurface = path.backSurface;
            ghost.center[0] = static_cast<float>(center.x);
            ghost.center[1] = static_cast<float>(center.y);
            ghost.radius = static_cast<float>(radius);
            candidates[candidateCount++] = candidate;
        }

        std::sort(candidates.begin(), candidates.begin() + candidateCount,
            [](const Candidate& l, const Candidate& r) { return l.peak > r.peak; });
        const int count = std::min(candidateCount, kMaxGhosts);
        for (int i = 0; i < count; ++i) {
            ghosts[i] = candidates[i].ghost;
        }
        return count;
    }
}
