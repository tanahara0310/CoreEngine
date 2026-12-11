#pragma once

#include "Graphics/RootSignature/RootSlot.h"
#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"

#include <d3d12.h>

#include <cstddef>
#include <cstdint>
#include <memory>

namespace CoreEngine
{
    class GraphicsCore;
    class PipelineStateManager;
    class RootSignatureManager;
    class ShaderProgramCache;

    /// @brief TerrainGrass.AS / MS の gGrass と同じ並び
    struct TerrainGrassConstants
    {
        float frustumPlanes[6][4];  ///< 視錐台の平面（xyz = 内向きの法線、w = 距離）
        float levelDistances[4];    ///< 段ごとの外側の距離 [m]（使わない段は最後の段と同じ）
        float bladeSpacing;
        float maxBladeHeight;
        float time;
        float prevTime;
        float windStrength;
        uint32_t materialCount;
        Vector2 windDirection;
        uint32_t levelCount;
        float widthStartDistance;   ///< 葉を太くし始める距離 [m]
        float translucencyScale;    ///< 材質の透けに掛ける倍率
        float pushRadius;           ///< カメラの足元の草を押し倒す半径 [m]（0 で押さない）
        Vector3 prevCameraPosition; ///< 前のフレームのカメラの位置 [m]（動きのベクトル用）
        float viewWiden;            ///< 横から見て細くなる葉を画面へ向けて太らせる割合（0 か 1）
    };
    static_assert(sizeof(TerrainGrassConstants) == 176, "TerrainGrassConstants は gGrass と同じ 176 バイト");
    static_assert(offsetof(TerrainGrassConstants, prevCameraPosition) == 160);
    static_assert(offsetof(TerrainGrassConstants, levelDistances) == 96);
    static_assert(offsetof(TerrainGrassConstants, bladeSpacing) == 112);
    static_assert(offsetof(TerrainGrassConstants, windDirection) == 136);
    static_assert(offsetof(TerrainGrassConstants, levelCount) == 144);

    /// @brief 描く区画（TerrainGrass.hlsli の GrassChunk と同じ並び）
    struct TerrainGrassChunk
    {
        int32_t x;          ///< 区画の最小の角（その段の区切りの番号）
        int32_t z;
        uint32_t level;     ///< 段
        uint32_t padding;
    };

    /// @brief 地形の草をメッシュシェーダで G バッファへ描く PSO（全部の地形で共用）
    /// @details 葉は世界に固定した間隔 kBladeSpacing の格子の点に置く。段 L は間隔を 2^L 倍にした格子の点の葉だけを描く。
    ///          4×4 枚を 1 つの区切り（MS の 1 組）、8×8 の区切りを 1 つの区画（AS の 1 組）にする
    class TerrainGrassPipeline {
    public:
        static constexpr float kBladeSpacing = 0.125f;   ///< いちばん細かい葉の格子の間隔 [m]
        static constexpr int32_t kPatchBlades = 4;       ///< 区切りの一辺の葉の数
        static constexpr int32_t kChunkPatches = 8;      ///< 区画の一辺の区切りの数
        static constexpr int32_t kMaxLevels = 4;         ///< 段の数の上限
        static constexpr float kJitter = 0.9f;           ///< 点からずらす幅（その葉の段の格子の間隔に対する割合）
        static constexpr float kClumpPullMax = 0.3f;     ///< 葉の根元を塊の中心へ寄せる距離の上限 [m]
        static constexpr float kChunkSize = kBladeSpacing * kPatchBlades * kChunkPatches; ///< 段 0 の区画の一辺 [m]

        /// @brief 共用の物を取る（無ければ作る。メッシュシェーダを使えない・作れなければ nullptr）
        static std::shared_ptr<TerrainGrassPipeline> Acquire(GraphicsCore& graphics, ShaderProgramCache& shaders);

        ~TerrainGrassPipeline();
        TerrainGrassPipeline(const TerrainGrassPipeline&) = delete;
        TerrainGrassPipeline& operator=(const TerrainGrassPipeline&) = delete;

        /// @brief ルートシグネチャと PSO を積む
        void Bind(ID3D12GraphicsCommandList* cmdList) const;

        /// @brief 地形の定数（gTerrain）を差す所
        RootSlot GetTerrainConstantsSlot() const { return terrainConstantsSlot_; }
        /// @brief 草の定数（gGrass）を差す所
        RootSlot GetGrassConstantsSlot() const { return grassConstantsSlot_; }
        RootSlot GetHeightMapSlot() const { return heightMapSlot_; }
        RootSlot GetControlMapSlot() const { return controlMapSlot_; }
        RootSlot GetColorMapSlot() const { return colorMapSlot_; }
        RootSlot GetMaterialsSlot() const { return materialsSlot_; }
        RootSlot GetChunksSlot() const { return chunksSlot_; }

    private:
        TerrainGrassPipeline() = default;
        bool Initialize(GraphicsCore& graphics, ShaderProgramCache& shaders);

        GraphicsCore* graphics_ = nullptr;
        std::shared_ptr<RootSignatureManager> rootSignature_;
        std::shared_ptr<PipelineStateManager> pipelineStates_;
        ID3D12PipelineState* pipelineState_ = nullptr;
        RootSlot terrainConstantsSlot_{};
        RootSlot grassConstantsSlot_{};
        RootSlot heightMapSlot_{};
        RootSlot controlMapSlot_{};
        RootSlot colorMapSlot_{};
        RootSlot materialsSlot_{};
        RootSlot chunksSlot_{};
    };
}
