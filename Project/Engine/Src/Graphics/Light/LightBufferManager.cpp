#include "pch.h"
#include "LightBufferManager.h"

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"

#include <algorithm>

namespace CoreEngine
{
    void LightBufferManager::Initialize(GraphicsCore& graphics, uint32_t maxDirectionalLights, uint32_t localLightRows)
    {
        graphics_ = &graphics;
        directionalLights_.Initialize(graphics, maxDirectionalLights, "DirectionalLights");
        lightCounts_.Initialize(graphics.GetUploadRing());
        localLights_.assign(localLightRows, LocalLightData{});
        localLightBuffer_.Create(graphics, sizeof(LocalLightData), localLightRows, "LocalLights");
        dirtyFirst_ = 0;
        dirtyLast_ = localLightRows;
    }

    void LightBufferManager::SetDirectionalLights(std::span<const DirectionalLightData> lights)
    {
        LightCounts constants = lightCounts_.Get();
        constants.directionalLightCount = directionalLights_.Set(lights);
        lightCounts_.Set(constants);
    }

    void LightBufferManager::SetLocalLight(uint32_t row, const LocalLightData& light)
    {
        if (row >= localLights_.size()) {
            return;
        }
        LocalLightData next = light;
        if (!next.HasSameShape(localLights_[row])) {
            next.flags |= LocalLightData::kMovedFlag;
        }
        if (localLights_[row] == next) {
            return;
        }
        localLights_[row] = next;
        const bool hasDirty = dirtyFirst_ < dirtyLast_;
        dirtyFirst_ = hasDirty ? (std::min)(dirtyFirst_, row) : row;
        dirtyLast_ = hasDirty ? (std::max)(dirtyLast_, row + 1) : row + 1;
    }

    void LightBufferManager::SetGridConstants(LightCounts constants)
    {
        constants.directionalLightCount = lightCounts_.Get().directionalLightCount;
        lightCounts_.Set(constants);
    }

    void LightBufferManager::UploadLocalLights(ID3D12GraphicsCommandList* cmdList)
    {
        if (!graphics_ || !cmdList || !localLightBuffer_.resource || dirtyFirst_ >= dirtyLast_) {
            return;
        }
        const std::span<const LocalLightData> rows =
            std::span<const LocalLightData>(localLights_).subspan(dirtyFirst_, dirtyLast_ - dirtyFirst_);
        const UploadAllocation upload = graphics_->GetUploadRing().AllocateArray<LocalLightData>(rows);
        if (!upload.IsValid()) {
            return;
        }
        Barrier::Transition(cmdList, localLightBuffer_.resource, D3D12_RESOURCE_STATE_COPY_DEST);
        cmdList->CopyBufferRegion(localLightBuffer_.resource.Get(), dirtyFirst_ * sizeof(LocalLightData),
            upload.resource, upload.resourceOffset, rows.size_bytes());
        Barrier::Transition(cmdList, localLightBuffer_.resource,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dirtyFirst_ = 0;
        dirtyLast_ = 0;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE LightBufferManager::GetLocalLightsSRVHandle() const
    {
        return localLightBuffer_.resource ? localLightBuffer_.srv.Gpu() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }
}
