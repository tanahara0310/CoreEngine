#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <array>
#include <cstdint>
#include <limits>
#include <functional>
#include <memory>
#include <vector>
#include <optional>

#include "Graphics/RHI/Command/FrameSync.h" // kMaxFramesInFlight
#include "ModelResource.h"
#include "ModelRenderContext.h"
#include "WorldTransform/WorldTransform.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Graphics/Model/TransformationMatrix.h"
#include "Graphics/Model/DeformedVertexBuffers.h"
#include "Graphics/Model/Skeleton/SkinCluster.h"
#include "Graphics/Render/DrawViewInfo.h"
#include "Graphics/Render/Model/ModelDrawPacket.h"
#include "Graphics/Render/Culling/ModelVisibility.h"

#include <span>

// 前方宣言
namespace CoreEngine {
    class Camera;
    class GraphicsCore;
    class LightBase;
    class ICustomShaderProvider;
    class CustomShaderPipeline;
    class ShaderMaterialSlot;
    class SurfaceMaterialPipeline;
    struct SurfaceMaterialVariant;
    struct Skeleton;
}

namespace CoreEngine
{
    /// @brief 配置された3Dモデルのインスタンスクラス
    /// ModelResourceへの参照と、個別のトランスフォーム・マテリアルを持つ
    class Model {
    public:
        /// @brief デフォルトコンストラクタ
        Model() = default;

        /// @brief WVP バッファとスキニングのバッファ・SRV / UAV を、描画中のフレームが終わってから返すよう預ける
        ~Model();

        /// @brief 指定マテリアルスロットに法線マップテクスチャがあるか確認
        bool HasNormalMap(size_t materialIndex = 0) const;

        /// @brief 指定マテリアルスロットに MetallicRoughness テクスチャがあるか確認
        bool HasMetallicRoughnessMap(size_t materialIndex = 0) const;

        /// @brief 指定マテリアルスロットに AO（陰影）テクスチャがあるか確認
        bool HasOcclusionMap(size_t materialIndex = 0) const;

        /// @brief 初期化
        /// @param resource 共有するModelResourceのポインタ
        /// @param ctx 描画依存コンテキスト
        /// @note スケルトンによる頂点の変形は作らない（`EnableSkinning()` で足す）
        void Initialize(ModelResource* resource, const ModelRenderContext& ctx);

        /// @brief スケルトンで頂点を変形して描くようにする（SkinCluster を作る）
        /// @return リソースがスケルトンとスキンの重みを持ち、SkinCluster を作れたら true
        /// @note 呼ばなければ、スケルトンを持つリソースも初期姿勢の頂点のまま通常モデルとして描く
        bool EnableSkinning();

        /// @brief モデルを描画（スキニングモデルか通常モデルかは内部で自動判別）
        /// @param transform ワールドトランスフォーム
        /// @param view ビュー/パス情報（カメラ・ビュー種別・GBufferパスか）。
        ///             Hi-Z 適用可否やモーションベクター履歴の更新可否はこの情報だけで決まる
        /// @param textureHandle テクスチャハンドル（省略時はモデル組み込みテクスチャを使用）
        void Draw(const WorldTransform& transform, const DrawViewInfo& view,
            D3D12_GPU_DESCRIPTOR_HANDLE textureHandle = {});

        /// @brief 初期化されているか確認
        /// @return 初期化済みならtrue
        bool IsInitialized() const;

        /// @brief マテリアルインスタンスを取得（パラメータの直接操作用。範囲外は nullptr）
        /// @details Copy-on-Write。未オーバーライドのスロットは初回呼び出し時に
        ///          ModelResource の共有デフォルトから複製する。
        MaterialInstance* GetMaterial(size_t materialIndex = 0);

        /// @brief マテリアルインスタンスを取得（読み取り専用。未オーバーライドならリソース共有のデフォルトを返す）
        const MaterialInstance* GetMaterial(size_t materialIndex = 0) const {
            if (materialIndex >= materialInstances_.size()) return nullptr;
            if (materialInstances_[materialIndex]) return materialInstances_[materialIndex].get();
            return resource_ ? resource_->GetDefaultMaterial(static_cast<uint32_t>(materialIndex)) : nullptr;
        }

        /// @brief マテリアルスロット数を取得
        size_t GetMaterialCount() const { return materialInstances_.size(); }

        /// @brief 全マテリアルスロットに対して処理を実行する（モデル全体のティントなどの設定用）
        /// @note fn は書き込み前提のため、全スロットを GetMaterial() 経由で materialize してから渡す
        void ForEachMaterial(const std::function<void(MaterialInstance*)>& fn) {
            for (size_t i = 0; i < materialInstances_.size(); ++i) {
                if (MaterialInstance* mat = GetMaterial(i)) fn(mat);
            }
        }

        /// @brief SkinClusterを持っているか確認
        /// @return SkinClusterがあればtrue
        bool HasSkinCluster() const;

        /// @brief 変形した後の頂点で描くか（骨で変形するか、外の計算が頂点を書く）
        bool HasDeformedVertices() const { return deformed_.has_value(); }

        /// @brief 外の計算（布）が書いた頂点で描くようにする
        /// @return 書き先。骨で変形するモデルは、骨の変形の書き先と同じ（RedoGPUSkinning の後に、変えたい頂点だけを書き換える）
        /// @note 次に描くまでに、頂点と 1 フレーム前の位置を書くこと
        DeformedVertexBuffers* EnableExternalDeformation();

        /// @brief 外の計算が書いた頂点で描くのをやめ、元の頂点へ戻す（骨で変形するモデルは、骨だけで変形した形へ戻す）
        void DisableExternalDeformation();

        /// @brief 今の姿勢の骨の変形を、済んでいてもやり直す（骨で変形しないモデルには何もしない）
        /// @note 変形した後の頂点を外の計算が書き換えるモデルは、計算の前に毎フレーム呼ぶ。
        void RedoGPUSkinning(ID3D12GraphicsCommandList* cmdList) { EnsureGPUSkinning(cmdList, nullptr, true); }

        // ===== レイトレーシング（動く形の BLAS） =====

        /// @brief マテリアルスロットの定数バッファの GPU アドレス（オーバーライドしていなければ共有の既定）
        /// @note レイトレーシング用の頂点変形（VertexAnimationDeformer）が描画と同じマテリアルを読むのに使う
        D3D12_GPU_VIRTUAL_ADDRESS GetMaterialCBVAddress(uint32_t materialIndex) const {
            return MaterialCBVForSlot(materialIndex);
        }

        /// @brief 今フレームの骨の変形を済ませ、変形した後の頂点バッファを BLAS の入力に使える状態にする
        /// @param cmdList 積み先（加速構造の構築と同じリスト）
        /// @param outChanged [out] 前に呼んだときから形が変わったか
        /// @return 変形した後の頂点バッファ（VertexData の並びで位置が先頭）。変形しないモデルは nullptr
        /// @note ここで済ませたスキニングは描画で再計算しない（フレーム 1 回のガードを共有する）
        ID3D12Resource* PrepareDeformedVerticesForRayTracing(ID3D12GraphicsCommandList* cmdList, bool& outChanged);

        /// @brief 変形した後の頂点バッファの ByteAddressBuffer SRV のヒープ内インデックス（変形しないモデルは UINT32_MAX）
        /// @note レイが当たった面の取り出しが、BLAS と同じ変形した後の頂点を読むのに使う
        uint32_t GetDeformedVertexBufferHeapIndex() const;

        /// @brief 今フレームの形の頂点バッファを、頂点バッファとして読める状態にして返す
        /// @param cmdList 積み先（骨で変形するモデルは、今フレームのスキニングがまだならここで済ませる）
        /// @return 変形するモデルは変形した後の頂点、それ以外は元の頂点（どちらも VertexData の並びで位置が先頭）
        D3D12_VERTEX_BUFFER_VIEW PrepareCurrentVertexBuffer(ID3D12GraphicsCommandList* cmdList);

        /// @brief 骨ごとのスケルトン空間の行列で SkinCluster のマトリックスパレットを更新する
        /// @param skeletonSpaceMatrices 骨の並びと同じ数の行列（SkinCluster が無ければ何もしない）
        void UpdateSkinCluster(std::span<const Matrix4x4> skeletonSpaceMatrices);

        /// @brief ModelResourceを取得
        /// @return ModelResourceへのポインタ（nullptrの場合は未初期化）
        ModelResource* GetModelResource();

        /// @brief ModelResourceを取得（const版）
        /// @return ModelResourceへのconstポインタ（nullptrの場合は未初期化）
        const ModelResource* GetModelResource() const;

        /// @brief カスタムシェーダー用フォワード PSO を設定する（nullptr = 既定シェーダーを使用）
        /// @note MeshRendererComponent がカスタムシェーダーの PSO を組むときに呼ぶ。直接呼ぶ必要はない。
        void SetCustomForwardPSO(ID3D12PipelineState* pso) { customForwardPSO_ = pso; }

        /// @brief カスタムシェーダー用 RootSignature を設定する（nullptr = 既定 RS を使用）
        /// @note MeshRendererComponent がカスタムシェーダーの PSO を組むときに呼ぶ。直接呼ぶ必要はない。
        void SetCustomRootSignature(ID3D12RootSignature* rs) { customRootSignature_ = rs; }

        /// @brief カスタムパイプラインオブジェクトを設定する（BindCustomResources に渡される）
        /// @note MeshRendererComponent がカスタムシェーダーの PSO を組むときに呼ぶ。直接呼ぶ必要はない。
        void SetCustomPipeline(const CustomShaderPipeline* pipeline) { customPipeline_ = pipeline; }

        /// @brief カスタムリソースバインドプロバイダを設定する（nullptr = なし）
        /// @note SetCustomForwardPSO() と合わせて MeshRendererComponent がカスタムシェーダーの PSO を組むときに呼ぶ。
        void SetCustomShaderProvider(const ICustomShaderProvider* provider) { customProvider_ = provider; }

        /// @brief カリングと LOD で境界を広げる量 [m]（頂点を動かすマテリアルで画面の端で消えないように）
        void SetBoundsPadding(float padding) { boundsPadding_ = padding; }
        float GetBoundsPadding() const { return boundsPadding_; }

        /// @brief 3D モデルのマテリアル（`名前.Surface.hlsl`）で描く
        /// @param pipeline マテリアルのシェーダのパイプライン（nullptr なら fallback で描く）
        /// @param fallback pipeline で組めない組み合わせを描くパイプライン（マゼンタ）。両方 nullptr なら既定のシェーダーで描く
        /// @param slot 値とテクスチャを持つ欄
        /// @note MeshRendererComponent がマテリアルを指したときに呼ぶ。直接呼ぶ必要はない。
        void SetSurfaceMaterial(SurfaceMaterialPipeline* pipeline, SurfaceMaterialPipeline* fallback, ShaderMaterialSlot* slot)
        {
            surfacePipeline_ = pipeline;
            surfaceFallback_ = fallback;
            surfaceSlot_ = slot;
        }

        /// @brief 描いている 3D モデルのマテリアルのパイプライン（指していないか組めなければ nullptr）
        SurfaceMaterialPipeline* GetSurfacePipeline() const { return surfacePipeline_; }

        /// @brief 3D モデルのマテリアルの値とテクスチャの欄（指していなければ nullptr）
        ShaderMaterialSlot* GetSurfaceSlot() const { return surfaceSlot_; }

    private:
        /// @brief 3D モデルのマテリアルの組み合わせを引く（指していなければ nullptr）
        const SurfaceMaterialVariant* ResolveSurfaceVariant(bool gBufferPass, bool skinned) const;

        /// @brief まわりの物を映す材質なら、その前方描画の組を引く
        /// @return 印の無い材質か、GBuffer か、独自のシェーダーで描くか、レイを撃てないフレームなら nullptr
        const SurfaceMaterialVariant* ResolveRayReflectionVariant(
            BaseModelRenderer& renderer, uint32_t materialIndex, bool gBufferPass, bool skinned) const;

        // 描画に必要な固定依存（ModelManager から注入される）
        ModelRenderContext renderContext_;

        // 参照するModelResource
        ModelResource* resource_ = nullptr;

        // インスタンス固有のマテリアル（マテリアルスロット数分。サブメッシュの materialIndex で参照）
        std::vector<std::unique_ptr<MaterialInstance>> materialInstances_;

        // 変形するモデルの即時描画（Draw）で直前に書いた WVP の場所（このフレームの UploadRing の中）
        D3D12_GPU_VIRTUAL_ADDRESS skinnedTransformAddress_ = 0;
        // モーションベクター用の前フレーム WVP と、それを書いたフレーム番号。
        // 「1 フレーム前に描いた」ときだけ有効。カリング・非アクティブ・プールの
        // 使い回しで描画が飛ぶと、保持している WVP は何フレームも前の（しばしば
        // 遠く離れた）位置になり、そのまま使うと巨大な嘘のモーションベクターになる。
        static constexpr uint64_t kInvalidMotionFrame = (std::numeric_limits<uint64_t>::max)();
        Matrix4x4 prevGameWVP_{};
        uint64_t prevGameWVPFrame_ = kInvalidMotionFrame;

        // SkinCluster（骨で変形する場合）
        std::optional<SkinCluster> skinCluster_;

        // 変形した後の頂点（骨で変形するか、外の計算が書く場合）
        std::optional<DeformedVertexBuffers> deformed_;
        // レイトレーシングへ最後に渡した形の番号
        uint64_t rayTracedVersion_ = 0;

        // カスタムシェーダー用フォワード PSO（nullptr = 既定 ModelRenderer の PSO を使用）
        ID3D12PipelineState* customForwardPSO_ = nullptr;

        // カスタムシェーダー用 RootSignature（nullptr = 既定 ModelRenderer の RS を使用）
        ID3D12RootSignature* customRootSignature_ = nullptr;

        // カスタムパイプラインオブジェクト（BindCustomResources に渡される）
        const CustomShaderPipeline* customPipeline_ = nullptr;

        // カスタムリソースバインドプロバイダ（nullptr = 追加バインドなし）
        const ICustomShaderProvider* customProvider_ = nullptr;

        // 3D モデルのマテリアル（どちらも nullptr = 既定のシェーダー）
        SurfaceMaterialPipeline* surfacePipeline_ = nullptr;
        SurfaceMaterialPipeline* surfaceFallback_ = nullptr;
        ShaderMaterialSlot* surfaceSlot_ = nullptr;

        // 可視性評価（LOD選択・Hi-Zオクルージョン判定）。最適化の実装詳細はこちらが持つ
        ModelVisibility visibility_;
        float boundsPadding_ = 0.0f;

        // 内部ヘルパーメソッド
        /// @brief 前フレーム WVP をモーションベクターに使ってよいか
        /// @param isGameView GameView（履歴を持つ唯一のビュー）で描いているか
        /// @param frame 今フレームの通し番号（Time::FrameCount）
        /// @return ちょうど 1 フレーム前に GameView で描いていれば true
        bool IsMotionHistoryUsable(bool isGameView, uint64_t frame) const;

        /// @brief マテリアルスロットの材質が両面で描くものか
        bool IsDrawnTwoSided(uint32_t materialIndex) const;

        /// @brief 即時描画（変形するモデル）用の WVP 行列データを、このフレームの UploadRing に書く
        void UpdateTransformationMatrix(const WorldTransform& transform, const DrawViewInfo& view);

        /// @brief GPUスキニング(CS)がまだ実行されていなければ実行する
        /// @details 同一フレーム内でForward/GBuffer/Shadowが同じモデルを描画する際、
        ///          スキニング計算を1回に統合するためのガード。
        /// @param cmdList コマンドリスト
        /// @param restorePSO Dispatch後に復元するグラフィックスPSO（CSのDispatchでPSOスロットが上書きされるため）
        /// @param redo 済んでいても実行する
        void EnsureGPUSkinning(ID3D12GraphicsCommandList* cmdList, ID3D12PipelineState* restorePSO, bool redo = false);

        /// @brief サブメッシュのマテリアルスロットに対応するマテリアル定数バッファのGPUアドレスを取得（範囲外はスロット0）
        /// @details オーバーライド未発生のスロットは ModelResource 共有のデフォルトマテリアルのアドレスを返す。
        D3D12_GPU_VIRTUAL_ADDRESS MaterialCBVForSlot(uint32_t materialIndex) const;

        /// @brief 変形した後の頂点で描く ModelDrawPacket を組み立てる
        ModelDrawPacket BuildDeformedDrawPacket(const SubMeshData& subMesh,
            D3D12_GPU_DESCRIPTOR_HANDLE baseColorTexture,
            D3D12_GPU_DESCRIPTOR_HANDLE normalTexture,
            D3D12_GPU_DESCRIPTOR_HANDLE metallicRoughnessTexture,
            D3D12_GPU_DESCRIPTOR_HANDLE occlusionTexture,
            D3D12_GPU_DESCRIPTOR_HANDLE emissiveTexture) const;
    };
}
