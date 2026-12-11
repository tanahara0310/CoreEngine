#pragma once

#include "Graphics/Primitive/IPrimitiveMeshGenerator.h"
#include "Graphics/Terrain/TerrainHeightfield.h"

#include <cstdint>
#include <memory>
#include <string>

namespace CoreEngine
{
    /// @brief 地形の高さの図の 1 区画を、形の誤差の内で三角形を減らしたモデルにする
    /// @details 形は Build で先に作っておき（区画ごとに並列に作れる）、生成器はそれを渡すだけ
    class TerrainChunkMeshGenerator : public IPrimitiveMeshGenerator {
    public:
        /// @brief 区画の形を作る
        /// @param field      高さの図
        /// @param chunkX・chunkZ 区画の番号
        /// @param chunkCells 区画の一辺のマスの数
        /// @param maxError   元の形からのずれの上限 [m]
        /// @details 頂点は地形の角を原点にした位置に置く。区画の縁の頂点は動かさないので、隣の区画と隙間ができない
        static ModelData Build(const TerrainHeightfield& field, uint32_t chunkX, uint32_t chunkZ,
            uint32_t chunkCells, float maxError);

        /// @param mesh     Build で作った形
        /// @param cacheKey モデルのキャッシュのキー（形が変わったら別のキーにする）
        TerrainChunkMeshGenerator(std::shared_ptr<const ModelData> mesh, std::string cacheKey);

        ModelData Generate() const override;
        std::string GetCacheKey() const override { return cacheKey_; }
        const char* GetDisplayName() const override { return "地形の区画"; }

        /// @brief 形はもう減らしてあるので、LOD は作らない
        bool UseLod() const override { return false; }

    private:
        std::shared_ptr<const ModelData> mesh_;
        std::string cacheKey_;
    };
}
