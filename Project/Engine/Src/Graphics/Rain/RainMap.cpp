#include "pch.h"
#include "RainMap.h"

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/RTInstanceMask.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Math/IntegerMath.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        // Include/Rain/RainMapCommon.hlsli と同じ値
        constexpr uint32_t kResolution = 1024;
        constexpr float kTexelsPerMeter = 8.0f;
        constexpr uint32_t kTileSize = 64;
        constexpr uint32_t kTileMargin = 20;
        constexpr uint32_t kWorkSize = kTileSize + 2 * kTileMargin;

        constexpr float kTileMeters = kTileSize / kTexelsPerMeter;
        constexpr uint32_t kGroupSize = 8;            ///< どのシェーダも 1 グループで 8x8 テクセル
        constexpr size_t kRefreshTilesPerFrame = 8;   ///< 動かない物が変わったときに、1 フレームで作り直す区画の数
        constexpr float kRayStartAboveCamera = 1000.0f; ///< レイの始点の、カメラからの高さ [m]
        constexpr float kRayDepth = 2000.0f;          ///< レイが下りる高さ [m]

        namespace TraceBind {
            enum Slot : size_t { RainMapUpdateConstants, gScene, gHeights, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RainMapUpdateConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gScene",                 ShaderBindingType::SRV, BindingUsage::Required },
                { "gHeights",               ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace FilterBind {
            enum Slot : size_t { RainMapUpdateConstants, gSource, gHeights, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RainMapUpdateConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gSource",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gHeights",               ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        namespace StoreBind {
            enum Slot : size_t { RainMapUpdateConstants, gSource, gRainMapOutput, gRainGroundOutput, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RainMapUpdateConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gSource",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gRainMapOutput",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gRainGroundOutput",      ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 整える 1 回分（小さい値を取ってから、大きい値を取る）
        struct FilterStep {
            int32_t x;
            int32_t z;
            uint32_t takesMax;
        };
        constexpr FilterStep kFilterSteps[] = { { 1, 0, 0 }, { 0, 1, 0 }, { 1, 0, 1 }, { 0, 1, 1 } };

        /// @brief 0 以上 count 未満へ巻き戻した番号
        size_t WrapIndex(int32_t value, int32_t count)
        {
            return static_cast<size_t>(((value % count) + count) % count);
        }
    }

    bool RainMap::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = graphics;
        const auto createPass = [&](ComputePass& pass, const wchar_t* path, const char* name,
            const ShaderBindingDecl* decls, size_t count) {
            return pass.Create(graphics_->GetDevice(), *shaderPrograms, path, name, RootSignatureConfig{}, decls, count);
            };
        constexpr uint32_t kWorkElements = kWorkSize * kWorkSize * RainGpu::kMaxMapTilesPerBatch;
        return createPass(tracePass_, L"Engine/Assets/Shaders/Rain/RainMapTrace.CS.hlsl", "RainMapTrace",
                TraceBind::kDecls, TraceBind::Count)
            && createPass(filterPass_, L"Engine/Assets/Shaders/Rain/RainMapFilter.CS.hlsl", "RainMapFilter",
                FilterBind::kDecls, FilterBind::Count)
            && createPass(storePass_, L"Engine/Assets/Shaders/Rain/RainMapStore.CS.hlsl", "RainMapStore",
                StoreBind::kDecls, StoreBind::Count)
            && work_[0].Create(*graphics_, sizeof(float), kWorkElements, "RainMapWork0")
            && work_[1].Create(*graphics_, sizeof(float), kWorkElements, "RainMapWork1")
            && UavTexture::Create(graphics_->GetDevice(), *graphics_->GetDescriptorAllocator(), heights_,
                UavTexture::MakeDesc(kResolution, kResolution, 1, DXGI_FORMAT_R32_FLOAT),
                heightsSrv_, "RainMapSRV", heightsUav_, "RainMapUAV")
            && UavTexture::Create(graphics_->GetDevice(), *graphics_->GetDescriptorAllocator(), ground_,
                UavTexture::MakeDesc(kResolution, kResolution, 1, DXGI_FORMAT_R8G8_UNORM),
                groundSrv_, "RainGroundSRV", groundUav_, "RainGroundUAV");
    }

    void RainMap::Update(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        const Vector2 slope{ input.rainDirection.x / input.rainDirection.y, input.rainDirection.z / input.rainDirection.y };
        const Vector2 center{ input.cameraPosition.x - slope.x * input.cameraPosition.y,
            input.cameraPosition.z - slope.y * input.cameraPosition.y };
        const int32_t firstX = static_cast<int32_t>(std::floor(center.x / kTileMeters + 0.5f)) - kTilesPerSide / 2;
        const int32_t firstZ = static_cast<int32_t>(std::floor(center.y / kTileMeters + 0.5f)) - kTilesPerSide / 2;

        const bool rebuildAll = view_.enabled == 0 || view_.slope.x != slope.x || view_.slope.y != slope.y;
        const bool isSceneChanged = signature_ != input.staticSceneSignature;
        signature_ = input.staticSceneSignature;

        std::vector<Tile> outdated;
        for (int32_t z = firstZ; z < firstZ + kTilesPerSide; ++z) {
            for (int32_t x = firstX; x < firstX + kTilesPerSide; ++x) {
                Tile& tile = tiles_[WrapIndex(z, kTilesPerSide) * kTilesPerSide + WrapIndex(x, kTilesPerSide)];
                if (rebuildAll || tile.x != x || tile.z != z) {
                    tile = { .x = x, .z = z };
                    outdated.push_back(tile);
                } else if (isSceneChanged) {
                    tile.isOutdated = true;
                }
            }
        }
        // 動かない物が変わった分は、少しずつ順に作り直す
        for (size_t step = 0, refreshed = 0; step < tiles_.size() && refreshed < kRefreshTilesPerFrame; ++step) {
            Tile& tile = tiles_[refreshCursor_];
            refreshCursor_ = (refreshCursor_ + 1) % tiles_.size();
            if (tile.isOutdated) {
                tile.isOutdated = false;
                outdated.push_back(tile);
                ++refreshed;
            }
        }

        view_.slope = slope;
        view_.center = { (static_cast<float>(firstX) + kTilesPerSide * 0.5f) * kTileMeters,
            (static_cast<float>(firstZ) + kTilesPerSide * 0.5f) * kTileMeters };
        view_.halfExtent = kTilesPerSide * 0.5f * kTileMeters;
        view_.enabled = 1;

        if (outdated.empty()) {
            return;
        }
        Barrier::Transition(cmdList, heights_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Barrier::Transition(cmdList, ground_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        for (size_t begin = 0; begin < outdated.size(); begin += RainGpu::kMaxMapTilesPerBatch) {
            const size_t count = (std::min)(outdated.size() - begin, static_cast<size_t>(RainGpu::kMaxMapTilesPerBatch));
            RebuildTiles(cmdList, input, std::span<const Tile>(outdated).subspan(begin, count));
        }
        constexpr D3D12_RESOURCE_STATES kReadState =
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        Barrier::Transition(cmdList, heights_, kReadState);
        Barrier::Transition(cmdList, ground_, kReadState);
    }

    void RainMap::RebuildTiles(ID3D12GraphicsCommandList* cmdList, const Input& input, std::span<const Tile> tiles)
    {
        const float topHeight = input.cameraPosition.y + kRayStartAboveCamera;
        RainGpu::MapUpdateConstants constants;
        constants.slope = view_.slope;
        constants.rayTopHeight = topHeight;
        constants.rayLength = kRayDepth / -input.rainDirection.y;
        constants.rainDirection = input.rainDirection;
        constants.instanceMask = RTInstanceMask::kStaticSolid;
        for (size_t i = 0; i < tiles.size(); ++i) {
            constants.tiles[i][0] = tiles[i].x;
            constants.tiles[i][1] = tiles[i].z;
        }
        UploadRing& uploadRing = graphics_->GetUploadRing();
        const UINT tileCount = static_cast<UINT>(tiles.size());
        constexpr uint32_t kWorkGroups = DivRoundUp(kWorkSize, kGroupSize);
        constexpr uint32_t kTileGroups = DivRoundUp(kTileSize, kGroupSize);

        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        Barrier::Transition(cmdList, work_[0].resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        {
            tracePass_.Bind(cmdList);
            const BindingTable& table = tracePass_.bindings;
            binder.Set(table[TraceBind::RainMapUpdateConstants], uploadRing.AllocateConstants(constants));
            binder.Set(table[TraceBind::gScene], input.scene);
            binder.Set(table[TraceBind::gHeights], work_[0].uav.Gpu());
            binder.ValidateBeforeDraw(table);
            cmdList->Dispatch(kWorkGroups, kWorkGroups, tileCount);
        }

        size_t source = 0;
        const auto switchToRead = [&](GpuStructuredBuffer& buffer) {
            Barrier::Transition(cmdList, buffer.resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            };
        for (const FilterStep& step : kFilterSteps) {
            const size_t target = 1 - source;
            switchToRead(work_[source]);
            Barrier::Transition(cmdList, work_[target].resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            constants.filterStep[0] = step.x;
            constants.filterStep[1] = step.z;
            constants.filterMax = step.takesMax;
            filterPass_.Bind(cmdList);
            const BindingTable& table = filterPass_.bindings;
            binder.Set(table[FilterBind::RainMapUpdateConstants], uploadRing.AllocateConstants(constants));
            binder.Set(table[FilterBind::gSource], work_[source].srv.Gpu());
            binder.Set(table[FilterBind::gHeights], work_[target].uav.Gpu());
            binder.ValidateBeforeDraw(table);
            cmdList->Dispatch(kWorkGroups, kWorkGroups, tileCount);
            source = target;
        }

        switchToRead(work_[source]);
        storePass_.Bind(cmdList);
        const BindingTable& table = storePass_.bindings;
        binder.Set(table[StoreBind::RainMapUpdateConstants], uploadRing.AllocateConstants(constants));
        binder.Set(table[StoreBind::gSource], work_[source].srv.Gpu());
        binder.Set(table[StoreBind::gRainMapOutput], heightsUav_.gpuHandle);
        binder.Set(table[StoreBind::gRainGroundOutput], groundUav_.gpuHandle);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(kTileGroups, kTileGroups, tileCount);
    }
}
