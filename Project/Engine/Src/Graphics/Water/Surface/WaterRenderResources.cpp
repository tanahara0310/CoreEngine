#include "pch.h"
#include "WaterRenderResources.h"
#include "Graphics/Atmosphere/AtmosphereManager.h"

namespace CoreEngine
{
    bool WaterRenderResources::HasReflectionTexture() const {
        return reflectionSRV.ptr != 0;
    }

    bool WaterRenderResources::HasSunVisibility() const {
        return sunVisibilitySRV.ptr != 0;
    }

    bool WaterRenderResources::HasSeabedHeight() const {
        return seabedHeightSRV.ptr != 0;
    }

    bool WaterRenderResources::HasShoreFoam() const {
        return shoreFoamSRV.ptr != 0;
    }

    bool WaterRenderResources::HasShoreMeshDisplacement() const {
        return shoreMeshDisplacementSRV.ptr != 0 && shoreMeshSurfaceSRV.ptr != 0;
    }

    bool WaterRenderResources::HasRingMeshDisplacement() const {
        return ringMeshDisplacementSRV.ptr != 0 && ringMeshSurfaceSRV.ptr != 0;
    }

    bool WaterRenderResources::HasSeaMap() const {
        return seaMapSRV.ptr != 0;
    }

    bool WaterRenderResources::HasRipple() const {
        return rippleSRV.ptr != 0;
    }

    bool WaterRenderResources::HasObjectFoam() const {
        return objectFoamSRV.ptr != 0 && objectFoamFlowSRV.ptr != 0;
    }

    bool WaterRenderResources::HasFoamPattern() const {
        return foamNetSRV.ptr != 0 && foamGrainSRV.ptr != 0;
    }

    bool WaterRenderResources::HasSceneDepth() const {
        return sceneDepthSRV.ptr != 0;
    }

    bool WaterRenderResources::HasSceneColor() const {
        return sceneColorSRV.ptr != 0;
    }

    bool WaterRenderResources::HasRefractionColor() const {
        return refractionColorSRV.ptr != 0;
    }

    bool WaterRenderResources::HasFFTOceanTextureSRVs() const {
        return fftDisplacementSRV.ptr != 0 && fftNormalSRV.ptr != 0;
    }

    bool WaterRenderResources::HasAtmosphere() const {
        return atmosphere != nullptr && atmosphere->IsConstantBufferReady()
            && cameraVolumeSRV.ptr != 0 && skyViewSRV.ptr != 0;
    }
}
