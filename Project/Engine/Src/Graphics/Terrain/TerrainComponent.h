#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/ObjectId.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Render/GBuffer/GBufferDrawers.h"
#include "Graphics/Terrain/TerrainHeightfield.h"
#include "Graphics/Terrain/TerrainSurfaceGpu.h"
#include "Graphics/Texture/Runtime/CpuWritableTexture2D.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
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
    class ShaderProgramCache;
    class TerrainGrassPipeline;
    class TerrainRenderPipeline;
    struct ViewInfo;

    namespace TerrainHeightGenerator
    {
        class Cache;
    }

    /// @brief 地形のブラシの種類
    enum class TerrainBrushTool : int32_t { None, Raise, Lower, Smooth, Flatten };

    /// @brief 地形のブラシ 1 回分の設定
    struct TerrainBrush
    {
        TerrainBrushTool tool = TerrainBrushTool::None;
        float radius = 12.0f;        ///< 半径 [m]
        float strength = 0.5f;       ///< 強さ（0〜1）
        float targetHeight = 0.0f;   ///< 平らにする高さ [m]（世界の Y）
    };

    /// @brief 高さの図で作る地面
    /// @details カメラを囲む入れ子の格子で G バッファへ描き、区画ごとのモデル（画面には描かない）で
    ///          影・水の映り込みと屈折・当たりを持つ。設定は `.terrain`、焼いた高さは同じ名前の `.terraindata` に置く。
    ///          オブジェクトの位置が地形の真ん中で、高さは位置の Y からの値。回転とスケールは使わない
    class TerrainComponent : public IComponent, public IGBufferDrawer {
    public:
        static constexpr const char* kNoiseTypeNames[] = {
            "OpenSimplex2", "OpenSimplex2S", "セル", "パーリン", "バリュー（なめらか）", "バリュー" };
        static constexpr const char* kFractalTypeNames[] = { "重ねない", "fBm", "尾根", "ピンポン" };
        static constexpr const char* kLayerTypeNames[] = { "ノイズ", "浸食", "画像" };
        static constexpr const char* kBlendModeNames[] = { "足す", "置き換える", "高い方", "低い方" };
        static constexpr const char* kShapeNames[] = { "全体", "円", "矩形" };
        static constexpr const char* kResolutionNames[] = { "65", "129", "257", "513", "1025", "2049", "4097" };

        /// @brief 区画の一辺のマスの数
        static constexpr uint32_t kChunkCells = 128;

        TerrainComponent();
        ~TerrainComponent() override;

        const char* GetTypeName() const override { return "Terrain"; }

        REFLECT_BEGIN(TerrainComponent, "地形")
            REFLECT_JSON(SaveLayersToJson, LoadLayersFromJson)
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

        const TerrainSettings& GetSettings() const { return settings_; }

        /// @brief 層の並びを保存形で書き足す（`layers`）
        void SaveLayersToJson(json& parameters) const;

        /// @brief 保存形の層の並びを読み、起きていれば高さを作り直す
        void LoadLayersFromJson(const json& parameters);

        /// @brief 地表の設定（材質の枠・規則・凹みの半径）を保存形で書き足す
        void SaveSurfaceToJson(json& parameters) const;

        /// @brief 保存形の地表の設定を読み、起きていれば地表の図を焼き直す
        void LoadSurfaceFromJson(const json& parameters);

        /// @brief 読み込んだ材質（材質の枠と同じ並び）
        const std::vector<TerrainMaterial>& GetSurfaceMaterials() const { return surfaceGpu_.GetMaterials(); }

        /// @brief 地表の図
        const TerrainSurfaceMaps& GetSurfaceMaps() const { return surface_; }

        /// @brief 草を生やさない円（世界の XZ [m] と半径 [m]）
        struct GrassExclusion {
            float x = 0.0f;
            float z = 0.0f;
            float radius = 0.0f;
        };

        /// @brief 持ち主ごとの草を生やさない円を差し替える（保存しない。空なら外す）
        /// @details 筆で刈った草とは別に持ち、地表の図を GPU へ写すときに重ねる
        void SetGrassExclusions(const void* owner, std::vector<GrassExclusion> circles);
        const AssetRef<TerrainAsset>& GetAsset() const { return asset_; }

        /// @brief 資産を指し、その設定と高さを読み込む
        void SetAsset(std::string_view pathOrName);

        /// @brief 今の設定で新しい資産（.terrain と .terraindata）を書き、それを指す
        /// @param assetPath `Application/Assets/…` の綴り（拡張子は .terrain）
        bool CreateAsset(const std::string& assetPath);

        /// @brief 変えた設定を、区画のモデルと資産へまだ移していないか
        bool HasPendingEdits() const { return pendingEdits_ || surfacePending_; }

        /// @brief 変えた設定を区画のモデルと資産へ移す
        void CommitEdits();

        /// @brief 今の設定から高さの図を作り直し、区画のモデルと資産へ移す（エディタだけ）
        void Rebuild();

        /// @brief 世界の位置 XZ の地面の高さ [m]（地形の外は端の高さ。高さの図が無ければ位置の Y）
        float GetHeight(float worldX, float worldZ) const;

        /// @brief レイが地面に最初に当たる点
        /// @param direction 向き（長さ 1）
        /// @return 地形の範囲の中で maxDistance までに当たれば true
        bool Raycast(const Vector3& origin, const Vector3& direction, float maxDistance, Vector3& hit) const;

        /// @brief 高さの図（無ければ nullptr）
        const TerrainHeightfield* GetHeightfield() const { return field_.get(); }

        /// @brief 高さか地表を作り直して確定するたびに増える番号（筆や塗りの途中では増えない）
        uint64_t GetRevision() const { return revision_; }

        /// @brief 区画のモデルの数
        size_t GetChunkCount() const { return chunks_.size(); }

        /// @brief 区画のモデルの三角形の合計
        uint32_t GetChunkTriangleCount() const { return chunkTriangleCount_; }

        /// @brief サンプルの矩形（両端を含む）
        struct SampleRect
        {
            uint32_t x0 = 0;
            uint32_t z0 = 0;
            uint32_t x1 = 0;
            uint32_t z1 = 0;
            bool valid = false;

            /// @brief 矩形を広げて rect を含める
            void Merge(const SampleRect& rect);
        };

        /// @brief ブラシで盛った分の矩形の写し
        struct BrushPatch
        {
            uint32_t resolution = 0;
            SampleRect rect;
            std::vector<float> values;
        };

        /// @brief 塗った材質と刈った草の矩形の写し
        struct PaintPatch
        {
            uint32_t resolution = 0;
            SampleRect rect;
            std::vector<uint16_t> values;
            std::vector<uint8_t> grass;
        };

#ifdef CORE_EDITOR
        /// @brief 層の並び（変えたら OnLayersEdited を呼ぶ）
        std::vector<TerrainLayer>& EditLayers() { return settings_.layers; }

        /// @brief 層を変えた後に高さを作り直す
        /// @param interactive 欄を動かしている途中なら true（浸食を回し直すことになるなら、手を離すまで待つ）
        void OnLayersEdited(bool interactive);

        /// @brief 浸食を回すのを手を離すまで待っているか
        bool IsRegenerationDeferred() const { return regenerationDeferred_; }

        /// @brief ブラシで盛った分を持っているか
        bool HasBrushDelta() const { return !brushDelta_.empty(); }

        /// @brief ブラシで塗り始める
        void BeginBrushStroke();

        /// @brief ブラシを 1 回当てる
        /// @param worldCenter 当てる中心（世界の位置）
        void ApplyBrush(const TerrainBrush& brush, const Vector3& worldCenter, float deltaSeconds);

        /// @brief ブラシで塗り終え、変えた区画のモデルと資産を書き直す
        /// @return 塗り始めの写し（何も変えていなければ rect が無効）
        BrushPatch EndBrushStroke();

        /// @brief 塗っている途中か
        bool IsBrushStroking() const { return stroking_; }

        /// @brief ブラシで盛った分のうち rect の写し
        BrushPatch CaptureBrushPatch(const SampleRect& rect) const;

        /// @brief 写しを戻し、変えた区画のモデルと資産を書き直す
        void RestoreBrushPatch(const BrushPatch& patch);

        /// @brief 地形の全部の矩形
        SampleRect GetWholeRect() const;

        /// @brief 材質の枠（変えたら OnSurfaceEdited(…, true) を呼ぶ）
        std::vector<std::string>& EditSurfaceMaterials() { return settings_.materials; }

        /// @brief 地表の規則（変えたら OnSurfaceEdited を呼ぶ）
        std::vector<TerrainSurfaceRule>& EditSurfaceRules() { return settings_.surfaceRules; }

        /// @brief 凹みを測る半径 [m]（変えたら OnSurfaceEdited を呼ぶ）
        float& EditConcavityRadius() { return settings_.concavityRadius; }

        /// @brief 地表の設定を変えた後に地表の図を焼き直す
        /// @param interactive 欄を動かしている途中なら true（資産へは手を離してから書く）
        /// @param reloadMaterials 材質の枠を変えたら true（材質のファイルと画像を読み直す）
        void OnSurfaceEdited(bool interactive, bool reloadMaterials);

        /// @brief 材質の中身を変えて地表の図を焼き直す（材質のファイルと資産へは、interactive でなくなってから書く）
        void SetSurfaceMaterial(size_t index, const TerrainMaterial& material, bool interactive);

        /// @brief 材質を塗った所があるか
        bool HasSurfacePaint() const;

        /// @brief 草を刈った所があるか
        bool HasGrassCut() const;

        /// @brief 材質を塗るか草を刈り始める
        void BeginPaintStroke();

        /// @brief 材質を 1 回塗る
        /// @param material 材質の枠の番号（TerrainSurfaceMaps::kMaxMaterials 以上なら塗った分を消す）
        /// @param worldCenter 当てる中心（世界の位置）
        /// @param strength 強さ（0〜1。1 で 0.2 秒ほどで塗りきる）
        void ApplyPaint(uint32_t material, const Vector3& worldCenter, float radius, float strength, float deltaSeconds);

        /// @brief 草を 1 回刈る（地表の図は焼き直さない）
        /// @param worldCenter 当てる中心（世界の位置）
        /// @param strength 強さ（0〜1。1 で 0.2 秒ほどで刈りきる）
        /// @param restore true なら刈った分を戻す
        void ApplyGrassCut(const Vector3& worldCenter, float radius, float strength, bool restore, float deltaSeconds);

        /// @brief 材質を塗るか草を刈り終え、資産を書き直す
        /// @return 塗り始めの写し（何も変えていなければ rect が無効）
        PaintPatch EndPaintStroke();

        /// @brief 材質を塗っている途中か
        bool IsPaintStroking() const { return painting_; }

        /// @brief 塗った材質と刈った草のうち rect の写し
        PaintPatch CapturePaintPatch(const SampleRect& rect) const;

        /// @brief 写しを戻し、地表の図と資産を書き直す
        void RestorePaintPatch(const PaintPatch& patch);
#endif

    private:
        /// @brief 区画の物 1 つ
        struct Chunk {
            uint32_t x = 0;
            uint32_t z = 0;
            ObjectId object{};
            std::string cacheKey;
            const void* modelResource = nullptr;
            uint32_t triangleCount = 0;
        };

        /// @brief 区画の番号の範囲（両端を含む）
        struct ChunkRange {
            uint32_t x0 = 0;
            uint32_t z0 = 0;
            uint32_t x1 = 0;
            uint32_t z1 = 0;
        };

        /// @brief サンプルの矩形にかかる区画の範囲（矩形が無効なら全部）。区画の境のサンプルは両隣の区画が使う
        ChunkRange GetChunkRange(const SampleRect& rect) const;

        /// @brief 保存形の層の並びと地表の設定を読む（無ければ変えない）
        void ReadLayers(const json& parameters);

        /// @brief 保存形の地表の設定を読む（無いキーは変えない）
        void ReadSurface(const json& parameters);

        /// @brief 資産から設定・高さ・地表を読み込み、GPU と区画のモデルへ移す
        void LoadFromAsset();

        /// @brief 材質のファイルと画像を読み込む
        void LoadSurfaceMaterials();

        /// @brief 地表の図が今の高さと設定に合わなければ、焼き直す（エディタ）か材質 0 だけの図にする
        /// @return 図を変えたら true
        bool EnsureSurface();

        /// @brief 地表の図の矩形を GPU へ写す（矩形が無効なら全部）。草を生やさない円を重ねる
        void UploadSurface(const SampleRect& rect = {});

        /// @brief 草を生やさない円を、地表の図のサンプルごとの刈る量にする
        void RasterizeGrassExclusions();

        void LoadSettingsFromAsset();
        bool LoadOrGenerateHeights();
        void RegenerateHeights(bool interactive);
        bool WriteAsset(const std::string& assetPath) const;
        void UploadHeightMap(const SampleRect& rect = {});
        void ReleaseHeightMap();
        void RebuildChunks(const SampleRect& rect = {});
        void DestroyChunk(const Chunk& chunk);
        void DestroyChunks();
        void SetChunksActive(bool active);
        /// @brief 区画のモデルのレイトレーシングの色を地表の色の図にする（図が無ければ 1 色）
        void ApplyChunkColor(GameObject& chunk) const;
        /// @brief 地表の色の図が作り直されていたら、全部の区画の色を差し直す
        void RefreshChunkColors();
        /// @brief 区画のモデルに差す地表の色の図の SRV（無ければ ptr = 0）
        D3D12_GPU_DESCRIPTOR_HANDLE GetChunkColorMap() const;
#ifdef CORE_EDITOR
        /// @brief 範囲の区画のモデルに影を落とさせるか切り替える
        void SetChunkShadows(const ChunkRange& range, bool cast);

        /// @brief 地表の図の矩形を焼く（矩形が無効なら全部）
        void BakeSurface(const SampleRect& rect = {});

        /// @brief 高さを変えた矩形から、地表の図を焼き直す矩形（凹みを測る半径の分を広げる）
        SampleRect ExpandSurfaceRect(const SampleRect& rect) const;
#endif
        std::string GetDataPath() const;

        /// @brief 地形の後に、カメラの近くの区画の草を描く
        /// @param terrainConstants 地形を描いた gTerrain
        /// @param heightMin 地形の低い所の世界の Y [m]
        /// @param heightMax 地形の高い所の世界の Y [m]
        /// @param prevCameraPosition 前のフレームのカメラの位置 [m]
        void DrawGrass(const RenderContext& context, const ViewInfo& view, uint64_t terrainConstants,
                       float heightMin, float heightMax, const Vector3& prevCameraPosition);

        AssetRef<TerrainAsset> asset_;
        TerrainSettings settings_;

        std::shared_ptr<const TerrainHeightfield> field_;
        GraphicsCore* graphics_ = nullptr;
        ModelManager* modelManager_ = nullptr;
        std::shared_ptr<TerrainRenderPipeline> pipeline_;
        ShaderProgramCache* shaders_ = nullptr;
        std::shared_ptr<TerrainGrassPipeline> grassPipeline_;
        bool grassPipelineFailed_ = false;
        CpuWritableTexture2D heightMap_;
        TerrainSurfaceMaps surface_;
        TerrainSurfaceGpu surfaceGpu_;

        std::vector<std::pair<const void*, std::vector<GrassExclusion>>> grassExclusions_;
        std::vector<uint8_t> exclusionCut_;    ///< 円で刈る量（地表の図と同じ並び。円が無ければ空）
        std::vector<uint32_t> uploadControl_;  ///< 円を重ねた制御の値（GPU へ写す写し）
        bool exclusionsDirty_ = false;

        std::vector<Chunk> chunks_;
        D3D12_GPU_DESCRIPTOR_HANDLE chunkColorMap_{};  ///< 全部の区画へ最後に差した地表の色の図
        uint32_t chunkTriangleCount_ = 0;
        uint32_t chunkGeneration_ = 0;
        uint32_t serial_ = 0;
        uint64_t revision_ = 0;

        Matrix4x4 prevViewProjection_{};
        Vector3 prevCameraPosition_{};
        uint64_t prevViewFrame_ = UINT64_MAX;

        bool awake_ = false;
        bool registered_ = false;
        bool pendingEdits_ = false;
        bool surfacePending_ = false;

#ifdef CORE_EDITOR
        /// @brief 層を重ねた高さ [m]（ブラシで盛った分を足す前）
        std::vector<float> baseHeights_;
        /// @brief ブラシで盛った分 [m]（空なら無い）
        std::vector<float> brushDelta_;
        std::unique_ptr<TerrainHeightGenerator::Cache> generatorCache_;
        bool regenerationDeferred_ = false;

        bool stroking_ = false;
        std::vector<float> strokeStartDelta_;
        SampleRect strokeRect_;
        std::shared_ptr<TerrainHeightfield> strokeField_;

        /// @brief 材質の色の画像の平均（リニア。材質の枠と同じ並び）
        std::vector<Vector3> materialImageAverages_;
        /// @brief 中身を変えてまだファイルへ書いていない材質（材質の枠と同じ並び）
        std::vector<bool> materialsDirty_;
        /// @brief .terraindata を書き直すべきか（読み込んだときに高さか地表を作り直した）
        bool dataFileStale_ = false;

        bool painting_ = false;
        std::vector<uint16_t> paintStart_;
        std::vector<uint8_t> grassCutStart_;
        SampleRect paintRect_;
#endif
    };
}
