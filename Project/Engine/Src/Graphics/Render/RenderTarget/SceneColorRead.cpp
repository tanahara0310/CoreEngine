#include "pch.h"
#include "SceneColorRead.h"

namespace CoreEngine
{
    void SceneColorRead::BeginFrame(D3D12_GPU_DESCRIPTOR_HANDLE snapshotSrv)
    {
        snapshotSrv_ = snapshotSrv;
        copyWanted_ = requested_ && snapshotSrv_.ptr != 0;
        requested_ = false;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE SceneColorRead::AcquireTransparentReadSRV()
    {
        if (snapshotSrv_.ptr == 0) {
            return fallbackSrv_;
        }
        requested_ = true;
        return snapshotSrv_;
    }
}
