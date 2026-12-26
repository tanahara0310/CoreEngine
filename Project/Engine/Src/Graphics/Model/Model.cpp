#include "pch.h"
#include "Model.h"
#include "ModelRenderContext.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Material/ShaderMaterialSlot.h"
#include "Graphics/Material/SurfaceMaterialPipeline.h"
#include "Camera/Camera.h"
#include "Camera/View/ViewInfo.h"
#include "Graphics/Render/Model/BaseModelRenderer.h"
#include "Graphics/Render/Model/Instancing/InstanceBatchManager.h"
#include "Graphics/Model/Skeleton/SkinClusterGenerator.h"
#include "Graphics/Model/Skeleton/SkinningComputeDispatcher.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"
#include "Math/MathCore.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <utility>


namespace CoreEngine
{

    Model::~Model() {
        GraphicsCore* const graphics = renderContext_.dxCommon;
        if (!graphics) {
            return;
        }

        if (skinCluster_) {
            SkinCluster& cluster = *skinCluster_;
            graphics->DeferRelease(std::move(cluster.influenceResource));
            graphics->DeferRelease(std::move(cluster.skinningParamsCB));
        }
        if (deformed_) {
            deformed_->DeferRelease(*graphics);
        }
    }

    void Model::Initialize(ModelResource* resource, const ModelRenderContext& ctx) {
        assert(resource && resource->IsLoaded());
        assert(ctx.IsComplete() && "ModelRenderContext must be fully initialized (use ModelManager to create models)");
        resource_ = resource;
        renderContext_ = ctx;

        // マテリアルスロット数分の枠だけ確保する（中身は Copy-on-Write で未確保のまま）。
        // オーバーライドが発生するまでは ModelResource 共有のデフォルトマテリアルを参照するため、
        // 同一モデルを複数配置してもマテリアルCBVアドレスが一致しインスタンシングバッチが統合される。
        const auto& materials = resource_->GetMaterials();
        const size_t materialCount = (std::max<size_t>)(materials.size(), 1);
        materialInstances_.clear();
        materialInstances_.resize(materialCount);
    }

    bool Model::EnableSkinning() {
        assert(IsInitialized());
        if (skinCluster_) {
            return true;
        }

        // スケルトンの実体はリソースまたはアニメーターが所有し、Model はコピーを持たない
        const auto& skeleton = resource_->GetSkeleton();
        const ModelData& modelData = resource_->GetModelData();
        if (!skeleton || modelData.skinClusterData.empty()) {
            return false;
        }
        DisableExternalDeformation();
        skinCluster_ = SkinClusterGenerator::CreateSkinCluster(
            *renderContext_.dxCommon,
            *skeleton,
            modelData,
            resource_->GetVertexBuffer(),
            resource_->GetVertexCount()
        );
        deformed_.emplace();
        deformed_->Create(*renderContext_.dxCommon, resource_->GetVertexCount(), "SkinCluster");
        return true;
    }

    DeformedVertexBuffers* Model::EnableExternalDeformation() {
        assert(IsInitialized());
        if (!deformed_) {
            deformed_.emplace();
            deformed_->Create(*renderContext_.dxCommon, resource_->GetVertexCount(), "Cloth");
            rayTracedVersion_ = 0;
        }
        return &*deformed_;
    }

    void Model::DisableExternalDeformation() {
        if (skinCluster_) {
            skinCluster_->needsGPUSkinning = true;
            return;
        }
        if (!deformed_) {
            return;
        }
        deformed_->DeferRelease(*renderContext_.dxCommon);
        deformed_.reset();
    }

    void Model::UpdateSkinCluster(std::span<const Matrix4x4> skeletonSpaceMatrices) {
        if (skinCluster_) {
            SkinClusterGenerator::Update(*skinCluster_, skeletonSpaceMatrices);
        }
    }

    void Model::EnsureGPUSkinning(ID3D12GraphicsCommandList* cmdList, ID3D12PipelineState* restorePSO, bool redo) {
        if (!skinCluster_) {
            return;
        }
        const bool moved = skinCluster_->needsGPUSkinning;
        SkinClusterGenerator::SettlePrevPose(*skinCluster_);
        if (!skinCluster_->needsGPUSkinning && !redo) {
            return;
        }
        assert(renderContext_.skinningDispatcher);

        renderContext_.skinningDispatcher->Dispatch(
            cmdList,
            renderContext_.dxCommon->GetSRVHeap(),
            *skinCluster_,
            *deformed_,
            resource_->GetVertexCount(),
            moved);
        skinCluster_->needsGPUSkinning = false;

        // Dispatch がPSOスロットを書き換えるため、呼び出し元パスのグラフィックスPSOへ戻す
        if (restorePSO) {
            cmdList->SetPipelineState(restorePSO);
        }
    }


    ID3D12Resource* Model::PrepareDeformedVerticesForRayTracing(ID3D12GraphicsCommandList* cmdList, bool& outChanged)
    {
        outChanged = false;
        if (!deformed_ || !cmdList) {
            return nullptr;
        }
        // 描画より先に今フレームの姿勢で変形しておく（描画側はフラグを見て再計算しない）
        EnsureGPUSkinning(cmdList, nullptr);
        deformed_->PrepareRead(cmdList);
        outChanged = deformed_->GetVersion() != rayTracedVersion_;
        rayTracedVersion_ = deformed_->GetVersion();
        return deformed_->GetVertexResource();
    }

    uint32_t Model::GetDeformedVertexBufferHeapIndex() const
    {
        return deformed_ ? deformed_->GetVertexHeapIndex() : UINT32_MAX;
    }

    D3D12_VERTEX_BUFFER_VIEW Model::PrepareCurrentVertexBuffer(ID3D12GraphicsCommandList* cmdList)
    {
        assert(cmdList);
        if (!deformed_) {
            return resource_->GetVertexBufferView();
        }
        EnsureGPUSkinning(cmdList, nullptr);
        deformed_->PrepareRead(cmdList);
        return deformed_->GetVertexBufferView();
    }

    bool Model::IsMotionHistoryUsable(bool isGameView, uint64_t frame) const
    {
        // GameView で「ちょうど 1 フレーム前に描いた」ときだけ前フレーム WVP を信用する。
        // 視錐台カリング・SetActive(false)・プールの使い回しで描画が飛んだ場合、
        // 保持している WVP は何フレームも前の位置なので、それを prevWVP にすると
        // 「1 フレームでそこまで動いた」という嘘のモーションベクターになる。
        // RT シャドウのテンポラル再投影はその嘘を信じて無関係な履歴を拾い、
        // カメラが動いている間だけ影がちらつく。
        if (!isGameView || prevGameWVPFrame_ == kInvalidMotionFrame) {
            return false;
        }
        return prevGameWVPFrame_ + 1 == frame;
    }

    void Model::UpdateTransformationMatrix(const WorldTransform& transform, const DrawViewInfo& view)
    {
        // 行列計算。VP は ViewInfo で確定済みなので毎モデルで掛け直さない。
        Matrix4x4 worldMatrix = transform.GetWorldMatrix();
        Matrix4x4 worldViewProjectionMatrix = worldMatrix * view.view->viewProjection;

        // モーションベクター履歴（prevWVP）は GameView 専用。GameView 以外は MV=0 で描く
        const bool isGameView = (view.viewType == RenderViewType::GameView);
        const uint64_t frame = Time::FrameCount();
        const bool hasMotionHistory = IsMotionHistoryUsable(isGameView, frame);

        TransformationMatrix transformation{};
        transformation.world = worldMatrix;
        // 履歴が無い（初回・カリング明け・プールの使い回し）ときは
        // prevWVP = currentWVP にしてモーションベクター=0を保証する
        transformation.prevWVP = hasMotionHistory ? prevGameWVP_ : worldViewProjectionMatrix;
        transformation.WVP = worldViewProjectionMatrix;
        transformation.worldInverseTranspose = MathCore::Matrix::Transpose(MathCore::Matrix::Inverse(worldMatrix));

        // このフレームの UploadRing に書き込む（描くたびに別の場所を取る）
        skinnedTransformAddress_ = renderContext_.dxCommon->GetUploadRing().AllocateConstants(transformation);
        assert(skinnedTransformAddress_ != 0);

        // 今フレームのWVPを次フレームの prevWVP として保存
        if (isGameView) {
            prevGameWVP_ = worldViewProjectionMatrix;
            prevGameWVPFrame_ = frame;
        }
    }

    const SurfaceMaterialVariant* Model::ResolveSurfaceVariant(bool gBufferPass, bool skinned) const
    {
        const SurfaceMaterialPipeline::Pass pass =
            gBufferPass ? SurfaceMaterialPipeline::Pass::GBuffer : SurfaceMaterialPipeline::Pass::Forward;
        if (surfacePipeline_) {
            if (const SurfaceMaterialVariant* variant = surfacePipeline_->GetVariant(pass, skinned)) {
                return variant;
            }
        }
        return surfaceFallback_ ? surfaceFallback_->GetVariant(pass, skinned) : nullptr;
    }

    const SurfaceMaterialVariant* Model::ResolveRayReflectionVariant(
        BaseModelRenderer& renderer, uint32_t materialIndex, bool gBufferPass, bool skinned) const
    {
        if (gBufferPass || customForwardPSO_) {
            return nullptr;
        }
        const MaterialInstance* material = GetMaterial(materialIndex);
        return (material && material->IsRayReflectionEnabled()) ? renderer.GetRayReflectionVariant(skinned) : nullptr;
    }

    void Model::Draw(const WorldTransform& transform, const DrawViewInfo& view,
        D3D12_GPU_DESCRIPTOR_HANDLE textureHandle) {

        assert(IsInitialized());
        assert(view.view && view.view->isValid);
        const Camera* camera = view.GetCamera();

        // 積み先はキュー実行側（RenderManager）が DrawViewInfo で明示的に渡す。
        // 自分で dxCommon->GetCommandList() を引くと、呼び出し元が積み先を制御できない。
        ID3D12GraphicsCommandList* cmdList = view.cmdList;
        assert(cmdList && "DrawViewInfo::cmdList must be supplied by the caller");

        const auto& subMeshes = resource_->GetSubMeshes();
        assert(!subMeshes.empty() && "Model must have at least one submesh");

        if (HasDeformedVertices()) {
            // 頂点を変形するモデルは、まとめずに 1 体ずつ描く
            UpdateTransformationMatrix(transform, view);

            BaseModelRenderer* renderer = renderContext_.skinnedRenderer;
            assert(renderer);

            EnsureGPUSkinning(cmdList, renderer->GetCurrentPipelineState());

            // 3D モデルのマテリアルはそのシェーダーの RS と PSO に差し替えて描き、今のパスの既定へ戻す
            // まわりの物を映すかは、先頭の材質の印で決める
            const SurfaceMaterialVariant* surface = ResolveSurfaceVariant(view.isGBufferPass, true);
            if (!surface) {
                surface = ResolveRayReflectionVariant(*renderer, 0, view.isGBufferPass, true);
            }
            bool surfaceBound = true;
            const BlendMode blendMode = view.isGBufferPass ? BlendMode::kBlendModeNone : renderer->GetCurrentBlendMode();
            if (surface) {
                cmdList->SetGraphicsRootSignature(surface->GetRootSignature());
                cmdList->SetPipelineState(surface->GetPipelineState(blendMode));
                renderer->BindPassSceneResources(cmdList, surface->modelBindings);
                surfaceBound = !surfaceSlot_
                    || surfaceSlot_->BindSurface(cmdList, *surface, renderContext_.dxCommon->GetUploadRing());
            }

            bool twoSidedBound = false;
            for (const auto& subMesh : subMeshes) {
                if (!surfaceBound) {
                    break;
                }
                // 片面と両面の材質が混ざるモデルは、変わる所で PSO だけを差し替える
                if (const bool twoSided = IsDrawnTwoSided(subMesh.materialIndex); twoSided != twoSidedBound) {
                    twoSidedBound = twoSided;
                    if (surface) {
                        cmdList->SetPipelineState(surface->GetPipelineState(blendMode, twoSided));
                    } else {
                        renderer->SetTwoSided(cmdList, twoSided);
                    }
                }
                const auto& textures = resource_->GetMaterialTextures(subMesh.materialIndex);
                D3D12_GPU_DESCRIPTOR_HANDLE baseColorTex = (textureHandle.ptr != 0)
                    ? textureHandle : textures.baseColor;

                ModelDrawPacket packet = BuildDeformedDrawPacket(
                    subMesh, baseColorTex, textures.normal,
                    textures.metallicRoughness, textures.occlusion, textures.emissive);

                if (surface) {
                    renderer->BindModelDrawPacket(cmdList, packet, surface->modelBindings);
                } else {
                    renderer->BindModelDrawPacket(cmdList, packet);
                }
            }
            if (surface) {
                renderer->RestorePassPipeline(cmdList);
            } else if (twoSidedBound) {
                renderer->SetTwoSided(cmdList, false);
            }
            return;
        }

        // 通常モデル: インスタンシングバッチに行列を Submit する（即時描画はしない）
        InstanceBatchManager* batch = renderContext_.instanceBatchManager;
        assert(batch);

        // 行列計算
        Matrix4x4 worldMatrix = transform.GetWorldMatrix();

        // ===== LOD 選択（AABB の画面投影サイズベース、詳細は ModelVisibility 側） =====
        const uint32_t lodIndex = ModelVisibility::SelectLod(*resource_, worldMatrix, camera, boundsPadding_);

        Matrix4x4 wvp = worldMatrix * view.view->viewProjection;

        // モーションベクター履歴（prevWVP）は GameView 専用（UpdateTransformationMatrix と同じ規約）
        const bool isGameView = (view.viewType == RenderViewType::GameView);
        const uint64_t frame = Time::FrameCount();

        TransformationMatrix mtx{};
        mtx.world = worldMatrix;
        mtx.WVP = wvp;
        mtx.prevWVP = IsMotionHistoryUsable(isGameView, frame) ? prevGameWVP_ : wvp;
        mtx.worldInverseTranspose = MathCore::Matrix::Transpose(MathCore::Matrix::Inverse(worldMatrix));
        if (isGameView) {
            prevGameWVP_ = wvp;
            prevGameWVPFrame_ = frame;
        }

        const bool isGBufferPass = view.isGBufferPass;
        const SurfaceMaterialVariant* surface = ResolveSurfaceVariant(isGBufferPass, false);
        const void* surfaceMaterial = (surface && surfaceSlot_) ? surfaceSlot_->GetBatchIdentity() : nullptr;

        // ===== Hi-Z オクルージョンカリング（メイン GameView の GBuffer 構築時のみ） =====
        // サブメッシュ単位で前々フレームの判定結果を参照し、遮蔽中の範囲だけ Submit をスキップする。
        // 適用可否は DrawViewInfo だけから決まる（呼び出し順やレンダラー状態に依存しない）。
        const bool occlusionEligible = isGBufferPass && isGameView;
        visibility_.BeginOcclusionQuery(renderContext_.hiZOcclusion, *resource_, worldMatrix,
            view.view->viewProjection, occlusionEligible, boundsPadding_);

        for (uint32_t i = 0; i < subMeshes.size(); ++i) {
            const auto& subMesh = subMeshes[i];

            if (!visibility_.IsSubMeshVisible(i)) {
                continue;
            }

            const auto& textures = resource_->GetMaterialTextures(subMesh.materialIndex);
            // マテリアルCBVはサブメッシュのマテリアルスロットに対応するインスタンスを使用
            const D3D12_GPU_VIRTUAL_ADDRESS materialCBV = MaterialCBVForSlot(subMesh.materialIndex);
            D3D12_GPU_DESCRIPTOR_HANDLE baseColorTex = (textureHandle.ptr != 0)
                ? textureHandle : textures.baseColor;

            // lodIndex の実際の範囲は DrawBatch 側で SubMeshData::GetLod がクランプする
            const SurfaceMaterialVariant* subMeshSurface = surface ? surface
                : ResolveRayReflectionVariant(*renderContext_.modelRenderer, subMesh.materialIndex, isGBufferPass, false);
            const InstanceBatchKey key = InstanceBatchKey::Make(
                resource_, i, lodIndex,
                baseColorTex, textures.normal, textures.metallicRoughness,
                textures.occlusion, textures.emissive,
                materialCBV, isGBufferPass,
                customForwardPSO_, customRootSignature_, customProvider_, customPipeline_,
                subMeshSurface, surfaceMaterial, IsDrawnTwoSided(subMesh.materialIndex));

            batch->Submit(key, mtx, materialCBV, surface ? surfaceSlot_ : nullptr);
        }
    }

// ===== ModelDrawPacket 組み立て =====

ModelDrawPacket Model::BuildDeformedDrawPacket(
    const SubMeshData& subMesh,
    D3D12_GPU_DESCRIPTOR_HANDLE baseColorTexture,
    D3D12_GPU_DESCRIPTOR_HANDLE normalTexture,
    D3D12_GPU_DESCRIPTOR_HANDLE metallicRoughnessTexture,
    D3D12_GPU_DESCRIPTOR_HANDLE occlusionTexture,
    D3D12_GPU_DESCRIPTOR_HANDLE emissiveTexture) const
{
    assert(skinnedTransformAddress_ != 0 && "UpdateTransformationMatrix must run before building the packet");
    assert(deformed_.has_value());
    assert(renderContext_.skinnedRenderer);

    ModelDrawPacket packet;
    // コンピュートシェーダが変形した後の頂点をそのまま使う
    packet.vertexBufferViews[0] = deformed_->GetVertexBufferView();
    packet.vertexBufferViewCount = 1;
    packet.indexBufferView = resource_->GetIndexBufferView();
    packet.indexCount = subMesh.indexCount;
    packet.startIndex = subMesh.startIndex;
    packet.instanceDataSRV = skinnedTransformAddress_;
    packet.instanceCount = 1;
    packet.materialCBV = MaterialCBVForSlot(subMesh.materialIndex);
    packet.baseColorSRV = baseColorTexture;
    packet.normalMapSRV = normalTexture;
    packet.metallicRoughnessSRV = metallicRoughnessTexture;
    packet.occlusionSRV = occlusionTexture;
    packet.emissiveSRV = emissiveTexture;
    packet.vertexColorSRV = resource_->GetVertexColorSRV();
    packet.isSkinned = true;
    packet.prevSkinnedPositionSRV = deformed_->GetPrevPositionSrv();
    return packet;
}

// ===== クエリ =====

D3D12_GPU_VIRTUAL_ADDRESS Model::MaterialCBVForSlot(uint32_t materialIndex) const {
    assert(!materialInstances_.empty());
    const size_t index = materialIndex < materialInstances_.size() ? materialIndex : 0;
    // オーバーライド済みならそちらを、未オーバーライドなら ModelResource 共有のデフォルトを使う
    if (materialInstances_[index]) {
        return materialInstances_[index]->GetGPUVirtualAddress();
    }
    const MaterialInstance* def = resource_->GetDefaultMaterial(static_cast<uint32_t>(index));
    return def ? def->GetGPUVirtualAddress() : 0;
}

bool Model::IsDrawnTwoSided(uint32_t materialIndex) const {
    // 範囲外の番号は、定数バッファと同じくスロット 0 の材質で描く
    const MaterialInstance* const material = GetMaterial(materialIndex < materialInstances_.size() ? materialIndex : 0);
    return material && material->IsDrawnTwoSided();
}

MaterialInstance* Model::GetMaterial(size_t materialIndex) {
    if (materialIndex >= materialInstances_.size()) {
        return nullptr;
    }
    if (!materialInstances_[materialIndex]) {
        // Copy-on-Write: 初回の書き込みアクセス時にのみ ModelResource の共有デフォルト値を複製する
        auto instance = std::make_unique<MaterialInstance>();
        instance->Initialize(*renderContext_.dxCommon);
        if (const MaterialInstance* def = resource_->GetDefaultMaterial(static_cast<uint32_t>(materialIndex))) {
            instance->FromJson(def->ToJson());
        }
        materialInstances_[materialIndex] = std::move(instance);
    }
    return materialInstances_[materialIndex].get();
}

bool Model::IsInitialized() const {
    return resource_ != nullptr && !materialInstances_.empty();
}

bool Model::HasSkinCluster() const {
    return skinCluster_.has_value();
}

bool Model::HasNormalMap(size_t materialIndex) const {
    if (!resource_ || materialIndex >= resource_->GetMaterials().size()) return false;
    return resource_->GetMaterialTextures(static_cast<uint32_t>(materialIndex)).hasNormal;
}

bool Model::HasMetallicRoughnessMap(size_t materialIndex) const {
    if (!resource_ || materialIndex >= resource_->GetMaterials().size()) return false;
    return resource_->GetMaterialTextures(static_cast<uint32_t>(materialIndex)).hasMetallicRoughness;
}

bool Model::HasOcclusionMap(size_t materialIndex) const {
    if (!resource_ || materialIndex >= resource_->GetMaterials().size()) return false;
    return resource_->GetMaterialTextures(static_cast<uint32_t>(materialIndex)).hasOcclusion;
}

ModelResource* Model::GetModelResource() {
    return resource_;
}

const ModelResource* Model::GetModelResource() const {
    return resource_;
}

}
