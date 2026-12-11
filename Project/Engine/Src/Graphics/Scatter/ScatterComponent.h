#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/ObjectId.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Render/GBuffer/GBufferDrawers.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/RHI/Resource/ReadbackRing.h"
#include "Graphics/Scatter/ScatterTypes.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Reflection/Reflect.h"

#include <d3d12.h>
#include <wrl.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class Model;
    class ModelManager;
    class ModelResource;
    class ScatterRenderPipeline;
    class ShaderProgramCache;
    class TerrainComponent;
    struct ScatterGround;

    /// @brief 岩や木のモデルを数多く置く（1 個ずつの GameObject にしない）
    /// @details 1 個を 32 バイトの記録で持ち、G バッファの段で GPU が見える個体を選んで
    ///          モデルの頂点シェーダーが読む行列を書き、今のモデルのシェーダーで間接描画する。
    ///          同じオブジェクトに地形があれば地形の上に、無ければオブジェクトの位置を真ん中にした
    ///          正方形の範囲に、種類ごとの間隔の格子に 1 つずつ、種類の規則に合う所へ置く。
    ///          資産（.scatter）を指すと、設定は資産に、置いた記録は .scatterdata に保存する
    class ScatterComponent : public IComponent, public IGBufferDrawer {
    public:
        /// @brief 種類の数の上限
        static constexpr size_t kMaxTypes = 64;
        /// @brief 1 つの大量配置に置ける数の上限
        static constexpr size_t kMaxInstances = 4'000'000;
        /// @brief 記録を並べる区画の一辺 [m]
        static constexpr float kChunkSize = 32.0f;
        /// @brief 当たりを 1 つの三角形の集まりへ束ねる区画の一辺 [m]
        static constexpr float kCollisionChunkSize = 128.0f;
        /// @brief 見えている数を分けて数える LOD の段の数
        static constexpr uint32_t kMaxLods = 3;
        /// @brief 見えている数を読む入れ物の数の上限
        static constexpr uint32_t kMaxVisibleStatsBuckets = 4096;

        ScatterComponent();
        ~ScatterComponent() override;

        const char* GetTypeName() const override { return "Scatter"; }

        REFLECT_BEGIN(ScatterComponent, "大量配置")
            REFLECT_JSON(SaveTypesToJson, LoadTypesFromJson)
            REFLECT_ASSET_REF(asset_, "配置の資産")
            REFLECT_PROPERTY(areaSize_, "範囲", p.range = Range(1.0f, 8192.0f, 1.0f),
                p.tooltip = "オブジェクトの位置を真ん中にした正方形の一辺 [m]。この中に置く（同じオブジェクトに地形があれば地形の大きさ）")
            REFLECT_READONLY_ACCESSOR("instanceCount", "置いた数", GetInstanceCountForDisplay)
        REFLECT_END()

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        void OnDestroy() override;
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;

        void DrawGBuffer(const RenderContext& context) override;

        /// @brief 種類の並びを保存形で書き足す（`types`）
        void SaveTypesToJson(json& parameters) const;

        /// @brief 保存形の種類の並びを読み、起きていれば置き直す
        void LoadTypesFromJson(const json& parameters);

        const std::vector<ScatterType>& GetTypes() const { return types_; }

        /// @brief 種類の並び（変えたら OnTypesEdited を呼ぶ）
        std::vector<ScatterType>& EditTypes() { return types_; }

        /// @brief 種類を変えた後に、モデルを読み直して置き直す
        void OnTypesEdited();

        /// @brief 置き直す（保存した記録を使わずに規則で置く）
        void Regenerate();

        /// @brief 種類・地面・位置が変わっていたら置き直す（描く前に毎回呼ぶ）
        void Refresh();

        /// @brief 今の設定で資産（.scatter と .scatterdata）を書き、それを指す
        bool CreateAsset(const std::string& assetPath);

        /// @brief 資産のパス（.scatter。指していなければ空）
        std::string GetAssetPath() const { return asset_.IsSet() ? asset_.GetPath() : std::string(); }

        /// @brief 同じオブジェクトの地形の上に置いているか
        bool IsOnTerrain() const { return placedTerrain_ != nullptr; }

        /// @brief 置いたときの注意（上限など）
        const std::vector<std::string>& GetWarnings() const { return warnings_; }

        /// @brief 同じオブジェクトの地形（無ければ nullptr）
        TerrainComponent* FindTerrain() const;

        /// @brief 置いた数
        size_t GetInstanceCount() const { return instances_.size(); }
        int GetInstanceCountForDisplay() const { return static_cast<int>(instances_.size()); }

        /// @brief 置いた記録
        const std::vector<ScatterInstance>& GetInstances() const { return instances_; }

        /// @brief 読めなかったモデルの数
        size_t GetMissingModelCount() const { return missingModels_; }

        /// @brief カメラから distance [m] の内にある、影を落とす種類の個体を順に渡す
        /// @param fn void(const Model& model, const Matrix4x4& world)
        void ForEachShadowCaster(const Vector3& cameraPosition, float distance,
            const std::function<void(const Model&, const Matrix4x4&)>& fn) const;

        /// @brief 当たりの区画の子の数
        size_t GetCollisionChunkCount() const { return collisionChunks_.size(); }

        /// @brief 当たりの三角形の数（全区画の和）
        size_t GetCollisionTriangleCount() const { return collisionTriangleCount_; }

        /// @brief 種類ごとの置いた数
        const std::vector<uint32_t>& GetPlacedCounts() const { return placedByType_; }

        // ===== 筆 =====

        /// @brief 筆で変えた分（手で消した種の番号と、手で置いた個体）
        struct EditState
        {
            std::vector<uint32_t> excludedSeeds;
            std::vector<ScatterInstance> manual;
        };

        /// @brief 筆で変えた分を控える
        EditState CaptureEdits() const { return EditState{ excludedSeeds_, manual_ }; }

        /// @brief 控えた筆の分へ戻し、変わった個体の区画の当たり・草・記録を作り直す
        void RestoreEdits(const EditState& state);

        /// @brief 円の中に種類 type の個体を置く（手で置いた個体として持つ）
        /// @details 同じ種類の個体から種類の間隔の半分より近い所には置かない。当たり・草・記録は FlushEdits で作り直す
        /// @param densityScale 種類の密度にかける倍率
        /// @return 置いた数
        size_t PaintInstances(uint32_t type, const Vector3& center, float radius, float densityScale);

        /// @brief 円の中の個体を消す（規則で置いた個体は種の番号を消した一覧へ足す）
        /// @details 当たり・草・記録は FlushEdits で作り直す
        /// @param type 消す種類（負なら全部の種類）
        /// @return 消した数
        size_t EraseInstances(const Vector3& center, float radius, int32_t type);

        /// @brief 筆で変えた区画の当たりと草を作り直し、記録を資産へ書く
        void FlushEdits();

        /// @brief 手で置いた個体の数
        size_t GetManualCount() const { return manual_.size(); }

        /// @brief 手で消した個体の数
        size_t GetExcludedCount() const { return excludedSeeds_.size(); }

        /// @brief 種類ごとの、ゲームの画面で見えている数（LOD の段ごと）。まだ読めていなければ空
        /// @details GPU が数えた数を、フレームの枠が回ってきてから読む（数フレーム遅れる）
        const std::vector<std::array<uint32_t, kMaxLods>>& GetVisibleCounts() const { return visibleByType_; }

    private:
        /// @brief 描くモデル 1 つ（種類の中のモデル 1 つ）
        struct Drawable
        {
            uint32_t type = 0;
            std::string path;
            std::unique_ptr<Model> model;
            const ModelResource* resource = nullptr;
            Vector3 boundsCenter{};
            float boundsRadius = 0.0f;
            uint32_t lodCount = 1;
            uint32_t firstBucket = 0;
        };

        /// @brief 記録の並びの中で、同じ区画に続けて並ぶ個体の組（外接球で近さを調べる）
        struct ChunkRange
        {
            Vector3 center{};
            float radius = 0.0f;
            uint32_t begin = 0;
            uint32_t end = 0;
        };

        /// @brief 間接描画 1 回（モデル・LOD の段・サブメッシュ）
        struct DrawCommand
        {
            uint32_t drawable = 0;
            uint32_t lod = 0;
            uint32_t subMesh = 0;
        };

        /// @brief 種類のモデルを読み直し、描く表を作り直す
        void LoadModels();

        /// @brief 地面に置く（保存した記録が今の入力と同じならそれを使う）
        void Place(const ScatterGround& ground);

        /// @brief 資産の設定と記録を読む
        void LoadFromAsset();

        /// @brief 記録の並びから区画の組を作り直す
        void BuildChunkRanges();

        /// @brief 当たりの区画の番号（X・Z）
        using CollisionKey = std::pair<int64_t, int64_t>;

        /// @brief 当たりの区画の子 1 つ
        struct CollisionChunk
        {
            ObjectId object{};
            size_t triangles = 0;
        };

        /// @brief 置く地面を今の地形・位置・範囲から作る（地形の高さがまだ読めなければ false）
        bool BuildGround(ScatterGround& ground) const;

        /// @brief 手で置いた個体を記録の末尾へ足す（モデルの無い種類は外す）
        void AppendManualInstances();

        /// @brief 種類ごとの置いた数を数え直す
        void CountPlacedByType();

        /// @brief 記録を変えた後に、数・区画の組を作り直し、GPU へ上げ直す印を付ける
        void OnInstancesChanged();

        /// @brief 筆で変えた個体の区画の当たり・草・記録を、FlushEdits で作り直す印を付ける
        void MarkEdited(const ScatterInstance& instance);

        /// @brief 記録・当たりの形・草を刈る半径から、当たりと草を作り直すかを決める値を出す
        void ComputeDerivedKeys(uint64_t& collisionKey, uint64_t& grassKey) const;

        /// @brief 当たりの区画（kCollisionChunkSize）ごとに、当たりの形を 1 つの三角形の集まりへ束ねた子を作り直す（保存しない）
        /// @param only 作り直す区画（nullptr なら全部）
        void RebuildCollision(const std::set<CollisionKey>* only = nullptr);

        /// @brief 当たりの区画の子を消す
        void DestroyCollision();

        /// @brief 当たりの区画の子を有効・無効にする
        void SetCollisionActive(bool active);

        /// @brief 同じオブジェクトの地形へ、草を生やさない円を渡す（active が false なら外す）
        void UpdateGrassExclusions(bool active);

        /// @brief 個体の描くモデル（種類のモデルが無ければ nullptr）
        const Drawable* FindDrawable(const ScatterInstance& instance) const;

        /// @brief 資産（.scatter と .scatterdata）を書く
        bool WriteAsset(const std::string& assetPath) const;

        /// @brief 置いた記録（.scatterdata）を書く
        bool WriteData(const std::string& assetPath) const;

        /// @brief 記録を GPU へ上げる（前のバッファは GPU が使い終えてから放す）
        void UploadInstances();

        /// @brief 数に合わせて GPU のバッファを用意する
        bool EnsureBuffers(uint32_t bucketCount, uint32_t commandCount);

        /// @brief GPU の初めは UAV のバッファを作る（足りていれば作らない）
        bool EnsureUavBuffer(GpuResource& buffer, uint64_t bytes, D3D12_RESOURCE_STATES state, const wchar_t* name);

        /// @brief 入れ物ごとの見えている数を読み戻し用のバッファへ写す
        void CopyVisibleCounts(ID3D12GraphicsCommandList* cmdList);

        /// @brief GPU が写し終えた見えている数を読み、種類と LOD の段ごとに足す
        void ReadVisibleCounts();

        /// @brief バッファを GPU が使い終えてから放す
        void ReleaseBuffer(GpuResource& buffer);
        void ReleaseGpu();

        std::vector<ScatterType> types_;
        AssetRef<ScatterAsset> asset_;
        float areaSize_ = 100.0f;

        std::vector<ScatterInstance> instances_;
        size_t generatedCount_ = 0;
        std::vector<uint32_t> excludedSeeds_;
        std::vector<ScatterInstance> manual_;
        ScatterData stored_;
        bool storedValid_ = false;
        uint64_t inputHash_ = 0;
        std::vector<std::string> warnings_;
        std::vector<Drawable> drawables_;
        std::vector<uint32_t> typeFirstDrawable_;
        std::vector<uint32_t> typeDrawableCount_;
        std::vector<DrawCommand> commands_;
        uint32_t bucketCount_ = 0;
        size_t missingModels_ = 0;
        uint64_t layoutRevision_ = 0;
        std::vector<uint32_t> placedByType_;
        std::vector<ChunkRange> chunkRanges_;

        std::map<CollisionKey, CollisionChunk> collisionChunks_;  ///< 当たりの区画の子
        size_t collisionTriangleCount_ = 0;
        std::set<CollisionKey> editedCollision_;  ///< 筆で変えた、当たりを作り直す区画
        bool editedGrass_ = false;                ///< 筆で草を刈る個体を変えたか
        bool editedData_ = false;                 ///< 筆で記録を変えたか
        uint64_t collisionKey_ = 0;  ///< 当たりを作ったときの記録・形・位置の値
        uint64_t grassKey_ = 0;      ///< 草を生やさない円を渡したときの記録と半径の値
        bool grassCleared_ = true;   ///< 草を生やさない円を渡したときの r.Scatter.ClearGrass

        bool modelsDirty_ = true;
        bool placementDirty_ = true;
        bool assetDirty_ = false;
        bool loadingAsset_ = false;
        bool placed_ = false;
        bool forcePlace_ = false;
        Vector3 placedOrigin_{};
        float placedAreaSize_ = 0.0f;
        const TerrainComponent* placedTerrain_ = nullptr;
        uint64_t placedRevision_ = 0;

        GraphicsCore* graphics_ = nullptr;
        ModelManager* modelManager_ = nullptr;
        ShaderProgramCache* shaders_ = nullptr;
        std::shared_ptr<ScatterRenderPipeline> pipeline_;
        bool pipelineFailed_ = false;

        Microsoft::WRL::ComPtr<ID3D12Resource> instanceBuffer_;
        bool instancesDirty_ = true;
        GpuResource counts_;
        GpuResource offsets_;
        GpuResource visible_;
        GpuResource args_;
        GpuResource matrices_;
        uint32_t matrixCapacity_ = 0;

        /// @brief 見えている数を写した枠の記録（描く表の版と、写した入れ物の数）
        struct VisibleStatsMeta
        {
            uint64_t layoutRevision = 0;
            uint32_t bucketCount = 0;
        };
        ReadbackRing<VisibleStatsMeta> visibleReadback_{};
        bool visibleReadbackReady_ = false;
        bool visibleReadbackFailed_ = false;
        uint64_t visibleCopiedFrame_ = UINT64_MAX;
        std::vector<std::array<uint32_t, kMaxLods>> visibleByType_;

        Matrix4x4 prevViewProjection_{};
        uint64_t prevViewFrame_ = UINT64_MAX;

        bool awake_ = false;
        bool registered_ = false;
    };
}
