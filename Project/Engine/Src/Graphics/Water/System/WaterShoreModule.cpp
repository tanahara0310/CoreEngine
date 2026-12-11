#include "pch.h"
#include "WaterShoreModule.h"

#include <algorithm>
#include <cmath>

#include "Camera/Camera.h"
#include "Graphics/Primitive/NestedGridMesh.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Graphics/Water/Foam/WaterShoreFoam.h"
#include "Graphics/Water/RayTracing/WaterSeabedRayTracingManager.h"
#include "Graphics/Water/Surface/WaterRenderResources.h"
#include "Graphics/Water/Surface/WaterShoreMeshDisplacement.h"
#include "Graphics/Water/Surface/WaterSurfaceComponent.h"
#include "Graphics/Water/Surface/WaterSurfaceMeshGenerator.h"
#include "Graphics/Water/System/WaterFrameContext.h"
#include "Graphics/Water/System/WaterSettings.h"
#include "Graphics/Water/Wave/WaterWaveModel.h"
#include "Scene/Feature/ISceneFeature.h"

namespace CoreEngine
{
    static_assert(WaterSeabedRayTracingManager::kResolution * WaterSeabedRayTracingManager::kTexelSize
            == WaterSurfaceMeshGenerator::kShoreSubdivisions * WaterSeabedRayTracingManager::kWindowSnapMeters,
        "岸の細かい格子の 1 マスは、海底の範囲の角を揃える格子の幅と同じ");

    void WaterShoreModule::UpdateWindow(const WaterFrameContext& frame, const WaterWaveCapabilities& waves)
    {
        window_ = {};
        WaterSeabedRayTracingManager* const seabed = frame.domain.GetRTEffects().Find<WaterSeabedRayTracingManager>();
        Camera* const camera = frame.scene.gameViewCamera3D;
        if (!seabed || !camera) {
            return;
        }

        const Vector3 cameraPosition = camera->GetPosition();
        const WaterSeabedWindow& window = seabed->UpdateWindow(cameraPosition.x, cameraPosition.z);
        if (!window.valid) {
            return;
        }

        window_.valid = true;
        window_.originXZ[0] = window.originX;
        window_.originXZ[1] = window.originZ;
        window_.size = window.size;
        window_.seabedSRV = seabed->GetSeabedSRVHandle(WaterSeabedRayTracingManager::ViewID::GameView);

        // 岸の格子は水面メッシュと重なる所だけを描く（頂点は水面メッシュの範囲へ寄せる）
        const Vector2 surfaceOrigin = frame.waterPlane.GetMeshOriginXZ();
        const Vector2 surfaceSize = frame.waterPlane.GetMeshSizeXZ();
        const bool overlapsSurface =
            window.originX < surfaceOrigin.x + surfaceSize.x && surfaceOrigin.x < window.originX + window.size
            && window.originZ < surfaceOrigin.y + surfaceSize.y && surfaceOrigin.y < window.originZ + window.size;

        window_.shoreMeshEnabled = window_.seabedSRV.ptr != 0
            && waves.shoreMesh
            && frame.settings.shoreFineMeshEnabled
            && overlapsSurface;

        // 岸の格子の外を囲む輪。輪 k の範囲は一辺が岸の格子の 2^k 倍で、角を輪の 2 マスの格子に揃える。
        // 輪の間隔が粗い格子の間隔に届くか、内側の段の範囲が水面メッシュを覆う所で止める
        if (window_.shoreMeshEnabled) {
            const Vector2 coarseCellSize = frame.waterPlane.GetMeshCellSizeXZ();
            const float coarseCell = (std::max)(coarseCellSize.x, coarseCellSize.y);
            const float shoreCell = window.size / static_cast<float>(WaterSurfaceMeshGenerator::kShoreSubdivisions);
            const uint32_t requested = (std::min)(frame.settings.meshRingCount, WaterSurfaceMeshGenerator::kMaxRingCount);
            float innerOriginX = window.originX;
            float innerOriginZ = window.originZ;
            float innerSize = window.size;
            for (uint32_t ring = 1; ring <= requested; ++ring) {
                const float scale = static_cast<float>(1u << ring);
                const float ringCell = shoreCell * scale;
                const bool innerCoversSurface =
                    innerOriginX <= surfaceOrigin.x && surfaceOrigin.x + surfaceSize.x <= innerOriginX + innerSize
                    && innerOriginZ <= surfaceOrigin.y && surfaceOrigin.y + surfaceSize.y <= innerOriginZ + innerSize;
                if (!(ringCell < coarseCell) || innerCoversSurface) {
                    break;
                }
                const float ringSize = window.size * scale;
                float* const origin = window_.ringOriginsXZ[ring - 1];
                origin[0] = NestedGridMesh::SnapRingOrigin(cameraPosition.x, ringSize, ringCell);
                origin[1] = NestedGridMesh::SnapRingOrigin(cameraPosition.z, ringSize, ringCell);
                innerOriginX = origin[0];
                innerOriginZ = origin[1];
                innerSize = ringSize;
                window_.ringCount = ring;
            }
        }

        // 岸の泡。同じフレームの WaterShoreFoamPass が同じ範囲で書く
        if (const WaterShoreFoam* foam = frame.domain.GetWaterShoreFoam(); foam && foam->IsActive()) {
            window_.shoreFoamSRV = foam->GetSRVHandle();
        }

        // 岸の格子の頂点の変位。同じフレームの WaterShoreMeshDisplacementPass が同じ範囲で書く
        if (const WaterShoreMeshDisplacement* displacement = frame.domain.GetWaterShoreMeshDisplacement();
            displacement && displacement->IsInitialized()) {
            window_.shoreMeshDisplacementReady = true;
            window_.shoreMeshDisplacementSrvIndex = displacement->GetSrvHeapIndex();
            window_.shoreMeshDisplacementSRV = displacement->GetDisplacementSRV();
            window_.shoreMeshSurfaceSRV = displacement->GetSurfaceSRV();
            window_.ringDisplacementSrvIndex = displacement->GetRingSrvHeapIndex();
            window_.ringDisplacementSRV = displacement->GetRingDisplacementSRV();
            window_.ringSurfaceSRV = displacement->GetRingSurfaceSRV();
        }
    }

    void WaterShoreModule::Capture(const WaterSurfaceComponent& waterPlane, WaterSurfaceData& snapshot) const
    {
        const bool seabedEnabled = window_.seabedSRV.ptr != 0 && window_.size > 0.0f;
        // RT と高さの問い合わせは岸の格子の形を頂点の変位から求めるので、変位を書けないときは粗い格子として扱う
        snapshot.shoreMeshEnabled =
            (window_.shoreMeshEnabled && seabedEnabled && window_.shoreMeshDisplacementReady) ? 1u : 0u;
        snapshot.shoreMeshDisplacementSrvIndex = window_.shoreMeshDisplacementSrvIndex;
        snapshot.shoreMeshOriginXZ[0] = window_.originXZ[0];
        snapshot.shoreMeshOriginXZ[1] = window_.originXZ[1];
        snapshot.shoreMeshSize = window_.size;
        snapshot.shoreMeshCellSize = window_.size / static_cast<float>(WaterSurfaceMeshGenerator::kShoreSubdivisions);
        snapshot.ringCount = snapshot.shoreMeshEnabled != 0 ? window_.ringCount : 0u;
        for (uint32_t ring = 0; ring < WaterSurfaceMeshGenerator::kMaxRingCount; ++ring) {
            snapshot.ringOriginsXZ[ring][0] = window_.ringOriginsXZ[ring][0];
            snapshot.ringOriginsXZ[ring][1] = window_.ringOriginsXZ[ring][1];
        }
        snapshot.ringDisplacementSrvIndex = window_.ringDisplacementSrvIndex;
        // 岸の格子の端は、外側の段（輪 1 か粗い格子）の三角形の形へ寄せる
        const Vector2 coarseCellSize = waterPlane.GetMeshCellSizeXZ();
        snapshot.shoreMeshBlendWidth = snapshot.ringCount > 0
            ? WaterSurfaceMeshGenerator::kRingBlendCells * 2.0f * snapshot.shoreMeshCellSize
            : (std::max)(coarseCellSize.x, coarseCellSize.y);
    }

    void WaterShoreModule::Bind(WaterFrameBinding& binding) const
    {
        if (!window_.valid) {
            return;
        }
        binding.resources.seabedHeightSRV = window_.seabedSRV;
        binding.seabedOriginXZ[0] = window_.originXZ[0];
        binding.seabedOriginXZ[1] = window_.originXZ[1];
        binding.seabedSize = window_.size;
        // 岸の格子の頂点は WaterShoreMeshDisplacementPass が書いた値で動かすので、書けないときは描かない
        binding.shoreMeshEnabled = window_.shoreMeshEnabled && window_.shoreMeshDisplacementReady;
        binding.resources.shoreFoamSRV = window_.shoreFoamSRV;
        if (binding.shoreMeshEnabled) {
            binding.resources.shoreMeshDisplacementSRV = window_.shoreMeshDisplacementSRV;
            binding.resources.shoreMeshSurfaceSRV = window_.shoreMeshSurfaceSRV;
            binding.meshRingCount = window_.ringCount;
            for (uint32_t ring = 0; ring < WaterSurfaceMeshGenerator::kMaxRingCount; ++ring) {
                binding.meshRingOriginsXZ[ring][0] = window_.ringOriginsXZ[ring][0];
                binding.meshRingOriginsXZ[ring][1] = window_.ringOriginsXZ[ring][1];
            }
            if (window_.ringCount > 0) {
                binding.resources.ringMeshDisplacementSRV = window_.ringDisplacementSRV;
                binding.resources.ringMeshSurfaceSRV = window_.ringSurfaceSRV;
            }
        }
    }
}
