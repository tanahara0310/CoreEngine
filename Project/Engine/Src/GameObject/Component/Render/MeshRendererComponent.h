#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/Component/Render/IRenderableComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Material/ShaderMaterialSlot.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Pipeline/CustomShaderPipeline.h"
#include "Graphics/RayTracing/RTObjectSettings.h"
#include "Graphics/Primitive/IPrimitiveMeshGenerator.h"
#include "Graphics/Texture/TextureManager.h"
#include "Math/Geometry/Shapes.h"
#include "Reflection/Reflect.h"

#include <memory>
#include <optional>
#include <string>

namespace CoreEngine
{
class ICustomShaderProvider;
class CustomShaderPipeline;

/// @brief メッシュの所有と描画を担うコンポーネント（ロード・カリング・AABB・ブレンド込み）。
/// @details メッシュの出どころはコンストラクタ引数で指定し、`Awake()` で自分でロードする。
///          そのため継承クラスを用意する必要がなく、`AddComponent<MeshRendererComponent>("x.obj")`
///          だけでモデルが出る。`TransformComponent` は無ければ自動で足す。
class MeshRendererComponent : public IComponent, public IRenderableComponent {
public:
    /// @brief メッシュを持たない状態で作る（後から Set*Mesh で指定）
    MeshRendererComponent() = default;

    /// @brief モデルファイルから静的メッシュを作る
    explicit MeshRendererComponent(std::string modelPath);

    /// @brief 手続き的メッシュ（プリミティブ）を作る
    explicit MeshRendererComponent(std::unique_ptr<IPrimitiveMeshGenerator> generator)
        : generator_(std::move(generator)), source_(Source::Primitive) {}

    ~MeshRendererComponent() override;

    const char* GetTypeName() const override { return "MeshRenderer"; }

    /// @brief トランスフォームを使う
    bool RequiresComponent(const IComponent& other) const override
    {
        return IsAnyOf<TransformComponent>(other);
    }

    REFLECT_DECLARE(MeshRendererComponent)

    // ===== シリアライズ =====
    // モデル・テクスチャ・ブレンドは型記述子が保存する

    /// @brief スロットごとのマテリアルを、どれか 1 つでもモデルの既定と違うときだけ書き出す
    /// @details `materials` はスロットごとの配列で、書くときは全スロットを書く。
    void SaveMaterialsToJson(json& parameters) const;

    /// @brief スロットごとのマテリアルを読む
    /// @note メッシュを読み込んだ後に当てる（まだ無ければ読み込むまで控える）。
    void LoadMaterialsFromJson(const json& parameters);

    // ===== メッシュの指定（Awake より前に呼ぶ） =====

    /// @brief モデルファイル（静的メッシュ）を指定する
    void SetModelFile(std::string modelPath);

    /// @brief スケルトン付きモデルを指定する（`AnimatorComponent` と併用する）
    /// @param initialPose 停止中に描く姿勢のクリップ（その最初のコマ。nullptr なら骨の初期の姿勢）
    void SetSkinnedModelFile(std::string modelPath, std::shared_ptr<const Animation> initialPose);

    /// @brief 指しているモデルファイルを、骨で頂点を変形して描くようにする（`AnimatorComponent` が呼ぶ）
    /// @param initialPose 停止中に描く姿勢のクリップ（nullptr なら骨の初期の姿勢）
    /// @return モデルファイルを指していれば true（読み込み直すのは `ReloadFromSpec`）
    bool UseSkinning(std::shared_ptr<const Animation> initialPose);

    /// @brief 手続き的メッシュを指定する
    void SetPrimitive(std::unique_ptr<IPrimitiveMeshGenerator> generator);

    /// @brief 指しているモデルファイル（型記述子とやり取りする値）
    Reflection::AssetRefValue GetModelAsset() const { return modelAsset_.GetValue(); }

    /// @brief モデルファイルを指し直す（Awake 済みなら読み込み直す）
    /// @note 何も指さない値を渡すと、ファイルから作ったメッシュを外す。
    void SetModelAsset(const Reflection::AssetRefValue& value);

    /// @brief プリミティブで作ったメッシュの形の名前（ファイルのメッシュや無しなら空）
    std::string GetPrimitiveName() const;

    /// @brief 上書きテクスチャを指定する（パスかファイル名。空ならモデル組み込みを使う）
    void SetTexture(std::string texturePath);

    /// @brief 指している上書きテクスチャ（型記述子とやり取りする値）
    Reflection::AssetRefValue GetTextureAsset() const { return textureAsset_.GetValue(); }

    /// @brief 上書きテクスチャを指し直す（何も指さない値ならモデル組み込みに戻す）
    void SetTextureAsset(const Reflection::AssetRefValue& value);

    /// @brief 全サブメッシュのベースカラーを差し替える上書きテクスチャの SRV（無ければ ptr = 0）
    D3D12_GPU_DESCRIPTOR_HANDLE GetTextureOverrideHandle() const { return texture_.gpuHandle; }

    /// @brief レイトレーシングで当たった面のベースカラーを差し替えるテクスチャの SRV を設定する（保存しない。ptr = 0 で外す）
    /// @details アルファは読まず不透明として当てる。上書きテクスチャより先に使う。UV はメッシュの UV をそのまま使う
    void SetRayTracingBaseColorOverride(D3D12_GPU_DESCRIPTOR_HANDLE handle) { rayTracingBaseColor_ = handle; }

    /// @brief レイトレーシングで当たった面のベースカラーを差し替えるテクスチャの SRV（無ければ ptr = 0）
    D3D12_GPU_DESCRIPTOR_HANDLE GetRayTracingBaseColorOverride() const { return rayTracingBaseColor_; }

    // ===== マテリアル（`名前.Surface.hlsl` を指す .mat） =====

    /// @brief マテリアル（.mat）をパスかファイル名で指す（空ならモデルのテクスチャとマテリアルの値で描く）
    /// @details 全サブメッシュを同じマテリアルのシェーダで描く。サブメッシュごとのテクスチャと値は `Surface()` の OUT に入る。
    void SetMaterial(const std::string& materialPath);

    /// @brief 指しているマテリアルのパス（指していなければ空）
    std::string GetMaterialPath() const { return surfaceMaterial_.GetPath(); }

    /// @brief マテリアルの欄（共有のマテリアルとこの部品だけの上書き）
    ShaderMaterialSlot& GetMaterialSlot() { return surfaceMaterial_; }

    /// @brief この部品だけマテリアルの値を上書きする
    void SetMaterialFloat(const std::string& name, float value);
    void SetMaterialInt(const std::string& name, int value);
    void SetMaterialVector(const std::string& name, const Vector4& value);

    /// @brief この部品だけマテリアルのテクスチャを上書きする（空のパスなら上書きをやめる）
    void SetMaterialTexture(const std::string& name, const std::string& texturePath);

    /// @brief この部品だけの上書きを全部やめる
    void ClearMaterialOverrides();

    /// @brief マテリアルの値を読む（上書き → マテリアルの順。無ければ 0）
    float GetMaterialFloat(const std::string& name) const;
    Vector4 GetMaterialVector(const std::string& name) const;

    /// @brief 指しているマテリアル（型記述子とやり取りする値）
    Reflection::AssetRefValue GetMaterialAsset() const { return surfaceMaterial_.GetAsset(); }
    void SetMaterialAsset(const Reflection::AssetRefValue& value);

    /// @brief カリングと LOD で境界を広げる量 [m]（頂点を動かすマテリアルで画面の端で消えないように）
    float GetBoundsPadding() const { return boundsPadding_; }
    void SetBoundsPadding(float padding);

    /// @brief カリングに使う箱を差し替える（頂点の動く範囲がモデルの元の形より広いもののため）
    /// @param bounds ローカル空間の箱。無効な箱なら、いつも画面に入っているとみなす
    void SetLocalBounds(const BoundingBox& bounds) { localBoundsOverride_ = bounds; }

    /// @brief カリングに使う箱をモデルのものへ戻す
    void ResetLocalBounds() { localBoundsOverride_.reset(); }

    // ===== レイトレーシング =====

    /// @brief レイトレーシングの設定（TLAS に載せるか・影を落とすか・反射と屈折に映るか）
    const RTObjectSettings& GetRayTracingSettings() const { return rayTracing_; }
    bool IsRayTracingEnabled() const { return rayTracing_.enabled; }
    void SetRayTracingEnabled(bool enabled) { rayTracing_.enabled = enabled; }
    RTVisibility GetCastShadows() const { return rayTracing_.castShadows; }
    void SetCastShadows(RTVisibility value) { rayTracing_.castShadows = value; }
    RTVisibility GetVisibleInReflections() const { return rayTracing_.reflected; }
    void SetVisibleInReflections(RTVisibility value) { rayTracing_.reflected = value; }

    /// @brief カスタムシェーダーを使う場合のプロバイダを登録する（所有権は移さない）
    void SetCustomShaderProvider(ICustomShaderProvider* provider) { customShaderProvider_ = provider; }

    /// @brief 描画パスを明示指定する（既定はメッシュ種別から自動判定）
    void SetRenderPassType(RenderPassType passType) { passTypeOverride_ = passType; }

    // ===== IRenderableComponent =====

    RenderPassType GetRenderPassType() const override;
    bool IsDrawnOnScreen() const override { return drawOnScreen_; }
    bool GetDrawOnScreen() const { return drawOnScreen_; }
    /// @brief 画面に描くか（false でも影・反射と屈折・当たり判定には使う）
    void SetDrawOnScreen(bool draw) { drawOnScreen_ = draw; }
    BlendMode GetBlendMode() const override { return blendMode_; }
    void SetBlendMode(BlendMode mode) override { blendMode_ = mode; }
    void Render(const DrawViewInfo& view) override { DrawIfVisible(view); }

    // ===== ライフサイクル =====

    /// @brief 指定されたメッシュとテクスチャをロードし、Transform を確保する
    void Awake() override;

    /// @brief 指定内容でメッシュを作り直す（`Awake()` より後に Set*Mesh した場合に呼ぶ）
    void ReloadFromSpec();

    /// @brief カスタムシェーダー PSO を作り直す（シェーダー切替時。水面の FFT 切替など）
    void RebuildCustomShaderPipeline() { BuildCustomShaderPipelineIfNeeded(); }

    // ===== アクセス =====

    Model* GetModel() { return model_.get(); }
    const Model* GetModel() const { return model_.get(); }
    bool HasModel() const { return model_ != nullptr; }
    const std::string& GetModelPath() const { return modelPath_; }

    const std::string& GetTextureName() const { return textureName_; }

    /// @brief 視錐台カリングを行い、通過したらモデルを描画する
    /// @return 実際に描画したら true
    bool DrawIfVisible(const DrawViewInfo& view);

    /// @brief ワールド空間の AABB（境界の余白を含む。カリング / Hi-Z / ピッキングの事前棄却用）
    BoundingBox GetWorldBoundingBox() const;

    /// @brief 兄弟の TransformComponent（描画に必要なワールド行列の出どころ）
    TransformComponent* GetTransformComponent() const { return ResolveTransform(); }

    /// @brief マテリアルのパイプラインをモデルへ渡す（マテリアル・シェーダ・モデルが変わったときだけ引き直す）
    /// @details 描画とレイトレの形の収集が、モデルのパイプラインを読む前に呼ぶ。
    /// @note カスタムシェーダーのプロバイダがあれば、マテリアルは使わない。
    void SyncSurfaceMaterial();

private:
    /// @brief メッシュの出どころ
    enum class Source { None, ModelFile, SkinnedModelFile, Primitive };

    /// @brief transform_ が未取得なら取りに行く
    TransformComponent* ResolveTransform() const;

    /// @brief 指定に従ってモデルを生成する
    void LoadMesh();

    /// @brief 控えたマテリアルをモデルの各スロットへ当てる（モデルの既定と同じスロットは当てない）
    void ApplyPendingMaterials();

    /// @brief テクスチャを読み込む（テクスチャ管理がまだ立っていなければ Awake まで控える。空なら外す）
    void LoadTexture(std::string texturePath);

    /// @brief カスタムシェーダー用 PSO を構築する（プロバイダ登録時のみ）
    void BuildCustomShaderPipelineIfNeeded();

    std::unique_ptr<Model> model_;
    std::unique_ptr<IPrimitiveMeshGenerator> generator_;
    std::string modelPath_;
    std::shared_ptr<const Animation> initialPose_;
    Source source_ = Source::None;
    AssetRef<ModelAsset> modelAsset_;  ///< 保存とインスペクタに出すモデルファイル
    bool awoken_ = false;              ///< Awake を済ませたか

    TextureManager::LoadedTexture texture_{};
    AssetRef<TextureAsset> textureAsset_;  ///< 保存とインスペクタに出す上書きテクスチャ
    std::string textureName_;
    std::string pendingTexturePath_;
    BlendMode blendMode_ = BlendMode::kBlendModeNone;
    float boundsPadding_ = 0.0f;
    std::optional<BoundingBox> localBoundsOverride_; ///< カリングに使う箱の差し替え（無ければモデルの箱）
    bool drawOnScreen_ = true;
    RTObjectSettings rayTracing_;
    D3D12_GPU_DESCRIPTOR_HANDLE rayTracingBaseColor_{};  ///< レイトレーシングだけのベースカラーの差し替え（保存しない）

    json pendingMaterials_;  ///< メッシュを読み込むまで控えるマテリアル（`materials` の配列）

    std::optional<RenderPassType> passTypeOverride_;

    ICustomShaderProvider* customShaderProvider_ = nullptr;
    // CustomShaderPipelineCache から得る共有パイプライン
    // （同一シェーダー＋同一設定の他コンポーネントと共有される）
    std::shared_ptr<CustomShaderPipeline> customShaderPipeline_;

    ShaderMaterialSlot surfaceMaterial_;            ///< マテリアル（`名前.Surface.hlsl` を指す .mat）
    bool surfaceSynced_ = false;                    ///< モデルへマテリアルのパイプラインを渡したか
    const ShaderMaterial* syncedMaterial_ = nullptr;
    std::string syncedShaderPath_;
    uint64_t syncedShaderRevision_ = 0;

    mutable TransformComponent* transform_ = nullptr;
};
}
