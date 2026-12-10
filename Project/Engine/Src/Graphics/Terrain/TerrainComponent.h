#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/ObjectId.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Render/GBuffer/GBufferDrawers.h"
#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/Terrain/TerrainHeightfield.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Reflection/Reflect.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class ModelManager;
    class TerrainRenderPipeline;

    /// @brief 高さの図で作る地面
    /// @details カメラを囲む入れ子の格子で G バッファへ描き、区画ごとのモデル（画面には描かない）で
    ///          影・水の映り込みと屈折・当たりを持つ。設定は `.terrain`、焼いた高さは同じ名前の `.terraindata` に置く。
    ///          オブジェクトの位置が地形の真ん中で、高さは位置の Y からの値。回転とスケールは使わない
    class TerrainComponent : public IComponent, public IGBufferDrawer {
    public:
        static constexpr const char* kNoiseTypeNames[] = {
            "OpenSimplex2", "OpenSimplex2S", "セル", "パーリン", "バリュー（なめらか）", "バリュー" };
        static constexpr const char* kFractalTypeNames[] = { "重ねない", "fBm", "尾根", "ピンポン" };
        static constexpr const char* kResolutionNames[] = { "65", "129", "257", "513", "1025", "2049", "4097" };

        /// @brief 区画の一辺のマスの数
        static constexpr uint32_t kChunkCells = 128;

        TerrainComponent();
        ~TerrainComponent() override;

        const char* GetTypeName() const override { return "Terrain"; }

        REFLECT_BEGIN(TerrainComponent, "地形")
            REFLECT_ASSET_REF(asset_, "地形の資産")
            REFLECT_ENUM_ACCESSOR("resolutionIndex", "サンプル数", GetResolutionIndex, SetResolutionIndex, kResolutionNames,
                p.tooltip = "一辺のサンプルの数。一辺の長さは (サンプル数 - 1) × 間隔")
            REFLECT_PROPERTY(settings_.spacing, "サンプルの間隔", p.range = Range(0.1f, 16.0f, 0.01f),
                p.tooltip = "サンプルどうしの間 [m]。一辺の長さは (サンプル数 - 1) × 間隔")
            REFLECT_PROPERTY(settings_.minHeight, "いちばん低い高さ", p.range = Range(-4000.0f, 4000.0f, 0.1f),
                p.tooltip = "高さの図の 0 に当たる高さ [m]（オブジェクトの位置の Y から）")
            REFLECT_PROPERTY(settings_.heightRange, "高さの幅", p.range = Range(1.0f, 4000.0f, 0.1f),
                p.tooltip = "いちばん低い所から高い所までの幅 [m]。16bit で刻むので、刻みは幅 / 65535")
            REFLECT_READONLY_ACCESSOR("sizeMeters", "一辺の長さ [m]", GetSizeMeters)
            REFLECT_ENUM_ACCESSOR("noiseType", "ノイズの種類", GetNoiseType, SetNoiseType, kNoiseTypeNames)
            REFLECT_ENUM_ACCESSOR("fractalType", "ノイズの重ね方", GetFractalType, SetFractalType, kFractalTypeNames,
                p.tooltip = "fBm は細かい起伏を足していく。尾根は尖った稜線、ピンポンは段々の模様になる")
            REFLECT_PROPERTY(settings_.noiseScale, "模様の大きさ", p.range = Range(1.0f, 20000.0f, 1.0f),
                p.tooltip = "いちばん大きい起伏の 1 周期のおよその長さ [m]")
            REFLECT_PROPERTY(settings_.amplitude, "起伏の高さ", p.range = Range(0.0f, 2000.0f, 0.1f),
                p.tooltip = "ノイズの -1〜1 に掛ける高さ [m]")
            REFLECT_PROPERTY(settings_.baseHeight, "基準の高さ", p.range = Range(-4000.0f, 4000.0f, 0.1f),
                p.tooltip = "ノイズが 0 の所の高さ [m]（オブジェクトの位置の Y から）")
            REFLECT_PROPERTY(settings_.octaves, "重ねる数", p.range = Range(1.0f, 12.0f, 1.0f))
            REFLECT_PROPERTY(settings_.lacunarity, "細かくする倍率", p.range = Range(1.0f, 4.0f, 0.01f),
                p.tooltip = "重ねるたびに模様を細かくする倍率")
            REFLECT_PROPERTY(settings_.gain, "弱める倍率", p.range = Range(0.0f, 1.0f, 0.01f),
                p.tooltip = "重ねるたびに起伏を弱める倍率")
            REFLECT_PROPERTY(settings_.seed, "乱数の種")
            REFLECT_METHOD("GetHeight", "地面の高さ", GetHeight,
                m.tooltip = "世界の位置 (x, z) の地面の高さ [m]。地形の外は端の高さ")
        REFLECT_END()

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        void Update() override;
        void OnDestroy() override;
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;

        void DrawGBuffer(const RenderContext& context) override;

        int GetResolutionIndex() const;
        void SetResolutionIndex(int index);
        float GetSizeMeters() const;

        TerrainNoiseType GetNoiseType() const { return settings_.noiseType; }
        void SetNoiseType(TerrainNoiseType type) { settings_.noiseType = type; }
        TerrainFractalType GetFractalType() const { return settings_.fractalType; }
        void SetFractalType(TerrainFractalType type) { settings_.fractalType = type; }

        const TerrainSettings& GetSettings() const { return settings_; }
        const AssetRef<TerrainAsset>& GetAsset() const { return asset_; }

        /// @brief 資産を指し、その設定と高さを読み込む
        void SetAsset(std::string_view pathOrName);

        /// @brief 今の設定で新しい資産（.terrain と .terraindata）を書き、それを指す
        /// @param assetPath `Application/Assets/…` の綴り（拡張子は .terrain）
        bool CreateAsset(const std::string& assetPath);

        /// @brief 変えた設定を、区画のモデルと資産へまだ移していないか
        bool HasPendingEdits() const { return pendingEdits_; }

        /// @brief 変えた設定を区画のモデルと資産へ移す
        void CommitEdits();

        /// @brief 今の設定から高さの図を作り直し、区画のモデルと資産へ移す（エディタだけ）
        void Rebuild();

        /// @brief 世界の位置 XZ の地面の高さ [m]（地形の外は端の高さ。高さの図が無ければ位置の Y）
        float GetHeight(float worldX, float worldZ) const;

        /// @brief 高さの図（無ければ nullptr）
        const TerrainHeightfield* GetHeightfield() const { return field_.get(); }

        /// @brief 区画のモデルの数
        size_t GetChunkCount() const { return chunks_.size(); }

        /// @brief 区画のモデルの三角形の合計
        uint32_t GetChunkTriangleCount() const { return chunkTriangleCount_; }

    private:
        /// @brief 区画の物 1 つ
        struct Chunk {
            ObjectId object{};
            std::string cacheKey;
            const void* modelResource = nullptr;
        };

        void LoadSettingsFromAsset();
        bool LoadOrGenerateHeights();
        void RegenerateHeights();
        bool WriteAsset(const std::string& assetPath) const;
        void UploadHeightMap();
        void ReleaseHeightMap();
        void RebuildChunks();
        void DestroyChunks();
        void SetChunksActive(bool active);
        std::string GetDataPath() const;

        AssetRef<TerrainAsset> asset_;
        TerrainSettings settings_;

        std::shared_ptr<const TerrainHeightfield> field_;
        GraphicsCore* graphics_ = nullptr;
        ModelManager* modelManager_ = nullptr;
        std::shared_ptr<TerrainRenderPipeline> pipeline_;
        GpuResource heightMap_;
        UniqueDescriptor heightMapSrv_;
        uint32_t heightMapResolution_ = 0;

        std::vector<Chunk> chunks_;
        uint32_t chunkTriangleCount_ = 0;
        uint32_t chunkGeneration_ = 0;
        uint32_t serial_ = 0;

        Matrix4x4 prevViewProjection_{};
        uint64_t prevViewFrame_ = UINT64_MAX;

        bool awake_ = false;
        bool registered_ = false;
        bool pendingEdits_ = false;
    };
}
