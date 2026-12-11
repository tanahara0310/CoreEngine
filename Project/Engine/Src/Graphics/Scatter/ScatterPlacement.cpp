#include "pch.h"
#include "ScatterPlacement.h"

#include "Graphics/Terrain/TerrainHeightfield.h"
#include "Graphics/Terrain/TerrainSurface.h"
#include "Math/MathCore.h"
#include "Math/Quaternion/Quaternion.h"
#include "Utility/Hash/Fnv1a.h"

#include "externals/FastNoiseLite/FastNoiseLite.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <unordered_set>

namespace CoreEngine
{
    namespace
    {
        constexpr float kRadToDeg = 180.0f / std::numbers::pi_v<float>;
        constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;

        /// @brief 1 つの種類で調べる格子の点の数の上限
        constexpr uint64_t kMaxCellsPerType = 16'000'000;

        /// @brief 乱数の使い道ごとの混ぜ値
        enum class Salt : uint32_t { Chance = 1, OffsetX, OffsetZ, Scale, Yaw, Variant, TiltAngle, TiltAxis };

        /// @brief 筆で置く個体の種の番号を、規則で置く個体と分ける混ぜ値
        constexpr uint32_t kPaintSeedSalt = 0x9E3779B9u;

        float Unit(uint32_t seed, Salt salt)
        {
            return ScatterHashToUnit(ScatterHash(seed, static_cast<uint32_t>(salt)));
        }

        /// @brief 真上 (0, 1, 0) を up へ向ける回転
        Quaternion FromUp(const Vector3& up)
        {
            const Vector3 axis{ up.z, 0.0f, -up.x };
            if (axis.x * axis.x + axis.z * axis.z < 1e-12f) {
                return MathCore::QuaternionMath::Identity();
            }
            return MathCore::QuaternionMath::MakeRotateAxisAngle(axis, std::acos(std::clamp(up.y, -1.0f, 1.0f)));
        }

        /// @brief 地面の高さ・傾き・凹み・材質の重みを読む
        class GroundSampler
        {
        public:
            explicit GroundSampler(const ScatterGround& ground)
                : ground_(ground)
                , cornerX_(ground.center.x - ground.size * 0.5f)
                , cornerZ_(ground.center.z - ground.size * 0.5f)
                , step_(ground.field && ground.field->IsValid() ? ground.field->spacing : 1.0f)
            {
            }

            float CornerX() const { return cornerX_; }
            float CornerZ() const { return cornerZ_; }

            bool HasField() const { return ground_.field && ground_.field->IsValid(); }

            float Height(float x, float z) const
            {
                if (!HasField()) {
                    return ground_.center.y;
                }
                return ground_.center.y + ground_.field->SampleHeight(x - cornerX_, z - cornerZ_);
            }

            Vector3 Normal(float x, float z) const
            {
                if (!HasField()) {
                    return Vector3{ 0.0f, 1.0f, 0.0f };
                }
                const float dx = Height(x + step_, z) - Height(x - step_, z);
                const float dz = Height(x, z + step_) - Height(x, z - step_);
                return Normalize(Vector3{ -dx, 2.0f * step_, -dz });
            }

            /// @brief 周りの平均の高さより低い分 [m]（2 つの輪の 16 点の平均と比べる）
            float Concavity(float x, float z, float radius) const
            {
                if (!HasField() || radius <= 0.0f) {
                    return 0.0f;
                }
                float sum = 0.0f;
                constexpr int kPoints = 8;
                for (int ring = 1; ring <= 2; ++ring) {
                    const float r = radius * static_cast<float>(ring) * 0.5f;
                    for (int i = 0; i < kPoints; ++i) {
                        const float angle = (static_cast<float>(i) + 0.5f * static_cast<float>(ring - 1)) * 2.0f
                            * std::numbers::pi_v<float> / kPoints;
                        sum += Height(x + std::cos(angle) * r, z + std::sin(angle) * r);
                    }
                }
                return sum / (kPoints * 2) - Height(x, z);
            }

            /// @brief 地表の材質の枠 material の重み（地表の図が無ければ 0）
            float MaterialWeight(float x, float z, int32_t material) const
            {
                const TerrainSurfaceMaps* const surface = ground_.surface;
                if (!surface || !surface->IsValid() || surface->resolution < 2) {
                    return 0.0f;
                }
                const float last = static_cast<float>(surface->resolution - 1);
                const float u = std::clamp((x - cornerX_) / ground_.size, 0.0f, 1.0f) * last;
                const float v = std::clamp((z - cornerZ_) / ground_.size, 0.0f, 1.0f) * last;
                const size_t index = static_cast<size_t>(std::lround(v)) * surface->resolution + static_cast<size_t>(std::lround(u));
                const uint32_t control = surface->control[index];
                const int32_t lower = static_cast<int32_t>(control & 31u);
                const int32_t upper = static_cast<int32_t>((control >> 5) & 31u);
                const float upperWeight = static_cast<float>((control >> 10) & 255u) / 255.0f;
                return (lower == material ? 1.0f - upperWeight : 0.0f) + (upper == material ? upperWeight : 0.0f);
            }

        private:
            const ScatterGround& ground_;
            float cornerX_;
            float cornerZ_;
            float step_;
        };

        /// @brief 種類のまだらのノイズ（地形の地表の規則と同じ作り）
        FastNoiseLite MakeNoise(const ScatterType& type)
        {
            FastNoiseLite noise;
            noise.SetSeed(type.noiseSeed);
            noise.SetNoiseType(FastNoiseLite::NoiseType_OpenSimplex2);
            noise.SetFractalType(FastNoiseLite::FractalType_FBm);
            noise.SetFractalOctaves(3);
            noise.SetFrequency(1.0f / type.noiseScale);
            return noise;
        }

        /// @brief 規則で決まる「置く確からしさ」（0〜1）
        float EvaluateRules(const ScatterType& type, const GroundSampler& sampler, const FastNoiseLite* noise, float baseY,
                            float x, float z, float height, const Vector3& normal, float concavityRadius)
        {
            float amount = 1.0f;
            if (type.slope.enabled) {
                amount *= type.slope.Evaluate(std::acos(std::clamp(normal.y, -1.0f, 1.0f)) * kRadToDeg);
            }
            if (amount > 0.0f && type.height.enabled) {
                amount *= type.height.Evaluate(height - baseY);
            }
            if (amount > 0.0f && type.concavity.enabled) {
                amount *= type.concavity.Evaluate(sampler.Concavity(x, z, concavityRadius));
            }
            if (amount > 0.0f && type.materialWeight.enabled) {
                amount *= type.materialWeight.Evaluate(sampler.MaterialWeight(x, z, type.material));
            }
            if (amount > 0.0f && noise) {
                const float value = noise->GetNoise(x - sampler.CornerX(), z - sampler.CornerZ()) * 0.5f + 0.5f;
                const float threshold = 1.0f - type.noiseCoverage;
                amount *= MathCore::SmoothStep(threshold - type.noiseFeather * 0.5f, threshold + type.noiseFeather * 0.5f, value);
            }
            return amount;
        }

        int64_t ChunkCoord(float value, float chunkSize)
        {
            return static_cast<int64_t>(std::floor(value / chunkSize));
        }

        /// @brief 種の番号の乱数で、地面の点に置く個体を作る
        /// @param amount 規則で決まる置く確からしさ（端ほど小さくする倍率に使う）
        ScatterInstance MakeInstance(const ScatterType& type, uint32_t typeIndex, uint32_t variants, uint32_t seed,
            float x, float z, float groundHeight, const Vector3& normal, float amount)
        {
            // Y 軸で回し、乱数で傾け、真上を地面の法線へ寄せる（積は右から順に回す）
            const Vector3 up = Normalize(Vector3{ normal.x * type.alignToSlope, 1.0f + (normal.y - 1.0f) * type.alignToSlope,
                normal.z * type.alignToSlope });
            const float yaw = Unit(seed, Salt::Yaw) * 2.0f * std::numbers::pi_v<float>;
            Quaternion rotation = MathCore::QuaternionMath::MakeRotateAxisAngle(Vector3{ 0.0f, 1.0f, 0.0f }, yaw);
            if (type.tilt > 0.0f) {
                const float axisAngle = Unit(seed, Salt::TiltAxis) * 2.0f * std::numbers::pi_v<float>;
                const Vector3 axis{ std::cos(axisAngle), 0.0f, std::sin(axisAngle) };
                rotation = MathCore::QuaternionMath::MakeRotateAxisAngle(axis, Unit(seed, Salt::TiltAngle) * type.tilt * kDegToRad)
                    * rotation;
            }
            rotation = FromUp(up) * rotation;

            ScatterInstance instance;
            instance.position = Vector3{ x, groundHeight - type.sink, z };
            instance.SetRotation(rotation.x, rotation.y, rotation.z, rotation.w);
            const float scale = type.scaleMin + (type.scaleMax - type.scaleMin) * Unit(seed, Salt::Scale);
            instance.scale = scale * (type.edgeScale + (1.0f - type.edgeScale) * amount);
            const uint32_t variant = (std::min)(static_cast<uint32_t>(Unit(seed, Salt::Variant) * static_cast<float>(variants)),
                variants - 1);
            instance.typeVariant = PackScatterTypeVariant(typeIndex, variant);
            instance.seed = seed;
            return instance;
        }
    }

    std::vector<ScatterInstance> PlaceScatter(const std::vector<ScatterType>& types, const std::vector<uint32_t>& variantCounts,
        const ScatterGround& ground, const std::vector<uint32_t>& excludedSeeds, const ScatterPlacementSettings& settings,
        std::vector<std::string>* warnings)
    {
        std::vector<ScatterInstance> instances;
        const GroundSampler sampler(ground);
        const std::unordered_set<uint32_t> excluded(excludedSeeds.begin(), excludedSeeds.end());
        const float minX = sampler.CornerX();
        const float minZ = sampler.CornerZ();
        const float maxX = minX + ground.size;
        const float maxZ = minZ + ground.size;

        for (size_t t = 0; t < types.size(); ++t) {
            const ScatterType type = types[t].Clamped();
            const uint32_t variants = t < variantCounts.size() ? variantCounts[t] : 0;
            if (!type.enabled || variants == 0 || type.density <= 0.0f) {
                continue;
            }
            // 格子は世界の原点に揃えるので、範囲を広げても今ある個体は動かない
            const float cell = type.spacing;
            const int64_t x0 = static_cast<int64_t>(std::floor(minX / cell));
            const int64_t x1 = static_cast<int64_t>(std::floor(maxX / cell));
            const int64_t z0 = static_cast<int64_t>(std::floor(minZ / cell));
            const int64_t z1 = static_cast<int64_t>(std::floor(maxZ / cell));
            const uint64_t cellCount = static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(z1 - z0 + 1);
            if (cellCount > kMaxCellsPerType) {
                if (warnings) {
                    warnings->push_back(std::format("種類「{}」は格子の点が {} 個で多すぎるので置きません（間隔を広げるか範囲を狭める）",
                        type.name, cellCount));
                }
                continue;
            }
            const FastNoiseLite noise = MakeNoise(type);
            const FastNoiseLite* const noisePointer = type.noise ? &noise : nullptr;
            const float chance = type.density * cell * cell / 100.0f;
            const float concavityRadius = ground.concavityRadius;
            for (int64_t z = z0; z <= z1; ++z) {
                for (int64_t x = x0; x <= x1; ++x) {
                    const uint32_t seed = ScatterHash(ScatterHash(type.seed, static_cast<uint32_t>(x)), static_cast<uint32_t>(z));
                    const float roll = Unit(seed, Salt::Chance);
                    if (roll >= chance || excluded.contains(seed)) {
                        continue;
                    }
                    const float px = (static_cast<float>(x) + Unit(seed, Salt::OffsetX)) * cell;
                    const float pz = (static_cast<float>(z) + Unit(seed, Salt::OffsetZ)) * cell;
                    if (px < minX || px >= maxX || pz < minZ || pz >= maxZ) {
                        continue;
                    }
                    const float groundHeight = sampler.Height(px, pz);
                    const Vector3 normal = sampler.Normal(px, pz);
                    const float amount = EvaluateRules(type, sampler, noisePointer, ground.center.y, px, pz, groundHeight, normal,
                        concavityRadius);
                    if (roll >= chance * amount) {
                        continue;
                    }
                    if (instances.size() >= settings.maxInstances) {
                        if (warnings) {
                            warnings->push_back(std::format("置ける数の上限 {} に達したので、残りは置きません", settings.maxInstances));
                        }
                        t = types.size();
                        break;
                    }

                    instances.push_back(MakeInstance(type, static_cast<uint32_t>(t), variants, seed, px, pz, groundHeight, normal,
                        amount));
                }
                if (t >= types.size()) {
                    break;
                }
            }
        }

        // 区画（Z・X の順）・種類の順に並べる
        const float chunkSize = (std::max)(settings.chunkSize, 1.0f);
        std::stable_sort(instances.begin(), instances.end(), [chunkSize](const ScatterInstance& a, const ScatterInstance& b) {
            const int64_t az = ChunkCoord(a.position.z, chunkSize);
            const int64_t bz = ChunkCoord(b.position.z, chunkSize);
            if (az != bz) {
                return az < bz;
            }
            const int64_t ax = ChunkCoord(a.position.x, chunkSize);
            const int64_t bx = ChunkCoord(b.position.x, chunkSize);
            if (ax != bx) {
                return ax < bx;
            }
            return a.GetType() < b.GetType();
        });
        return instances;
    }

    std::vector<ScatterInstance> PaintScatter(const std::vector<ScatterType>& types, const std::vector<uint32_t>& variantCounts,
        const ScatterGround& ground, uint32_t typeIndex, float centerX, float centerZ, float radius, float densityScale)
    {
        std::vector<ScatterInstance> instances;
        if (typeIndex >= types.size() || radius <= 0.0f || densityScale <= 0.0f) {
            return instances;
        }
        const ScatterType type = types[typeIndex].Clamped();
        const uint32_t variants = typeIndex < variantCounts.size() ? variantCounts[typeIndex] : 0;
        if (variants == 0) {
            return instances;
        }
        const GroundSampler sampler(ground);
        const float minX = sampler.CornerX();
        const float minZ = sampler.CornerZ();
        const float maxX = minX + ground.size;
        const float maxZ = minZ + ground.size;
        const float cell = type.spacing;
        const float chance = (std::min)(type.density * densityScale * cell * cell / 100.0f, 1.0f);
        const uint32_t paintSeed = type.seed ^ kPaintSeedSalt;
        const int64_t x0 = static_cast<int64_t>(std::floor((centerX - radius) / cell));
        const int64_t x1 = static_cast<int64_t>(std::floor((centerX + radius) / cell));
        const int64_t z0 = static_cast<int64_t>(std::floor((centerZ - radius) / cell));
        const int64_t z1 = static_cast<int64_t>(std::floor((centerZ + radius) / cell));
        for (int64_t z = z0; z <= z1; ++z) {
            for (int64_t x = x0; x <= x1; ++x) {
                const uint32_t seed = ScatterHash(ScatterHash(paintSeed, static_cast<uint32_t>(x)), static_cast<uint32_t>(z));
                if (Unit(seed, Salt::Chance) >= chance) {
                    continue;
                }
                const float px = (static_cast<float>(x) + Unit(seed, Salt::OffsetX)) * cell;
                const float pz = (static_cast<float>(z) + Unit(seed, Salt::OffsetZ)) * cell;
                const float dx = px - centerX;
                const float dz = pz - centerZ;
                if (dx * dx + dz * dz > radius * radius || px < minX || px >= maxX || pz < minZ || pz >= maxZ) {
                    continue;
                }
                instances.push_back(MakeInstance(type, typeIndex, variants, seed, px, pz, sampler.Height(px, pz),
                    sampler.Normal(px, pz), 1.0f));
            }
        }
        return instances;
    }

    uint64_t ComputeScatterInputHash(const std::vector<ScatterType>& types, const std::vector<uint32_t>& variantCounts,
        const ScatterGround& ground, const ScatterPlacementSettings& settings)
    {
        uint64_t hash = Fnv1a::kOffsetBasis;
        constexpr uint32_t kPlacementVersion = 1;
        Fnv1a::MixValue(hash, kPlacementVersion);
        for (size_t t = 0; t < types.size(); ++t) {
            // 描き方だけの値は置き方に関わらないので混ぜない
            json type = types[t].Clamped().ToJson();
            type.erase("name");
            type.erase("drawDistance");
            type.erase("minScreenSize");
            type.erase("lod1ScreenSize");
            type.erase("lod2ScreenSize");
            type.erase("castShadow");
            type.erase("collision");
            type.erase("clearGrassRadius");
            Fnv1a::MixString(hash, type.dump());
            Fnv1a::MixValue(hash, t < variantCounts.size() ? variantCounts[t] : 0u);
        }
        Fnv1a::MixValue(hash, ground.center);
        Fnv1a::MixValue(hash, ground.size);
        Fnv1a::MixValue(hash, ground.concavityRadius);
        Fnv1a::MixValue(hash, settings.chunkSize);
        if (ground.field && ground.field->IsValid()) {
            const TerrainHeightfield& field = *ground.field;
            Fnv1a::MixValue(hash, field.resolution);
            Fnv1a::MixValue(hash, field.spacing);
            Fnv1a::MixValue(hash, field.minHeight);
            Fnv1a::MixValue(hash, field.heightRange);
            Fnv1a::MixBytes(hash, field.heights.data(), field.heights.size() * sizeof(uint16_t));
        }
        const bool usesMaterial = std::any_of(types.begin(), types.end(),
            [](const ScatterType& type) { return type.enabled && type.materialWeight.enabled; });
        if (usesMaterial && ground.surface && ground.surface->IsValid()) {
            Fnv1a::MixValue(hash, ground.surface->resolution);
            Fnv1a::MixBytes(hash, ground.surface->control.data(), ground.surface->control.size() * sizeof(uint32_t));
        }
        return hash;
    }
}
