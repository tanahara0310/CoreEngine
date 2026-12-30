#include "pch.h"
#include "LightGrid.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Math/IntegerMath.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Profiler/ProfileZone.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvDebugGrid{ "r.Light.DebugGrid", false,
            "画素ごとに、届きうる点光源・スポット・エリアの数を色で見せる（灰色 0 灯・青 1 灯・緑 16 灯・赤 64 灯以上）" };

        constexpr uint32_t kTileSize = 64;     ///< 画面用の升の 1 辺 [画素]
        constexpr uint32_t kSliceCount = 32;   ///< 画面用の奥行きの段の数
        constexpr uint32_t kBlockSize = 4;     ///< 計算の 1 グループが受け持つ升の 1 辺
        constexpr float kFirstSliceDepth = 1.0f;    ///< いちばん手前の段の奥の端 [m]
        constexpr float kLastSliceDepth = 1000.0f;  ///< いちばん奥の段の手前の端の上限 [m]
        constexpr D3D12_RESOURCE_STATES kShaderReadState =
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        namespace BuildBind {
            enum Slot : size_t { gLightGridBuild, gLightGridBounds, gLightGridCells, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "gLightGridBuild",  ShaderBindingType::CBV, BindingUsage::Required },
                { "gLightGridBounds", ShaderBindingType::SRV, BindingUsage::Required },
                { "gLightGridCells",  ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief カメラから光の届く範囲までの距離を、範囲の半径で割った値（中にいれば 0）
        float GetPriority(float distance, float radius)
        {
            return (std::max)(distance - radius, 0.0f) / radius;
        }
    }

    void LightGrid::Initialize(GraphicsCore& graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = &graphics;
        shaderPrograms_ = shaderPrograms;
        for (Storage* const storage : { &screen_, &world_ }) {
            storage->list.Initialize(graphics, kMaxLights, "LightGrid_List");
            storage->bounds.Initialize(graphics, kMaxLights, "LightGrid_Bounds");
        }
        EnsureCells(screen_, 1, "LightGrid_ScreenCells");
        EnsureCells(world_, kWorldSize * kWorldSize * kWorldSize * kWorldLevels, "LightGrid_WorldCells");
        Clear();
    }

    void LightGrid::Clear()
    {
        for (Storage* const storage : { &screen_, &world_ }) {
            storage->set.lightCount = 0;
            storage->set.list = storage->list.Srv();
            storage->set.cells = storage->cells.resource ? storage->cells.srv.Gpu() : D3D12_GPU_DESCRIPTOR_HANDLE{};
        }
        screenConstants_ = LightCounts{};
        screenConstants_.gridDebugView = cvDebugGrid.Get() ? 1u : 0u;
    }

    bool LightGrid::EnsurePipelines()
    {
        if (pipelinesReady_ || pipelinesFailed_) {
            return pipelinesReady_;
        }
        const RootSignatureConfig config;
        ID3D12Device* const device = graphics_->GetDevice();
        pipelinesReady_ = shaderPrograms_
            && screen_.pass.Create(device, *shaderPrograms_, L"Engine/Assets/Shaders/Light/LightGridScreen.CS.hlsl",
                "LightGridScreen", config, BuildBind::kDecls, BuildBind::Count)
            && world_.pass.Create(device, *shaderPrograms_, L"Engine/Assets/Shaders/Light/LightGridWorld.CS.hlsl",
                "LightGridWorld", config, BuildBind::kDecls, BuildBind::Count);
        pipelinesFailed_ = !pipelinesReady_;
        if (pipelinesFailed_) {
            Logger::GetInstance().Errorf(LogCategory::Graphics,
                "LightGrid: 格子を作る計算シェーダを用意できないので、点光源・スポット・エリアは照らしません");
        }
        return pipelinesReady_;
    }

    bool LightGrid::EnsureCells(Storage& storage, uint32_t cellCount, const char* debugName)
    {
        if (storage.cellCapacity >= cellCount) {
            return true;
        }
        storage.cells.Release(*graphics_);
        storage.cellCapacity = 0;
        if (!storage.cells.Create(*graphics_, sizeof(uint32_t), cellCount * kCellStride, debugName)) {
            return false;
        }
        storage.cellCapacity = cellCount;
        return true;
    }

    void LightGrid::LimitCandidates(Storage& storage, const char* gridName)
    {
        std::vector<Candidate>& candidates = storage.candidates;
        if (candidates.size() > kMaxLights) {
            if (!storage.hasWarnedOverflow) {
                storage.hasWarnedOverflow = true;
                Logger::GetInstance().Warnf(LogCategory::Graphics,
                    "ライト: {}に届く数（{}）が上限の {} 灯を超えたので、遠い物から外しました",
                    gridName, candidates.size(), kMaxLights);
            }
            std::nth_element(candidates.begin(), candidates.begin() + kMaxLights, candidates.end(),
                [](const Candidate& a, const Candidate& b) { return a.priority < b.priority; });
            candidates.resize(kMaxLights);
            std::sort(candidates.begin(), candidates.end(),
                [](const Candidate& a, const Candidate& b) { return a.row < b.row; });
        } else {
            storage.hasWarnedOverflow = false;
        }
    }

    void LightGrid::Build(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, uint32_t width, uint32_t height,
        std::span<const LocalLightData> lights)
    {
        CORE_PROFILE_ZONE("LightGrid::Build");
        Clear();
        if (!graphics_ || !cmdList || !view.isValid || width == 0 || height == 0) {
            return;
        }

        constexpr float kWorldHalfSize =
            kWorldCellSize * static_cast<float>(1u << (kWorldLevels - 1)) * static_cast<float>(kWorldSize / 2);
        screen_.candidates.clear();
        world_.candidates.clear();
        worldCenter_ = view.position;
        for (uint32_t row = 0; row < lights.size(); ++row) {
            const LocalLightData& light = lights[row];
            if (light.range <= 0.0f) {
                continue;
            }
            const float radius = light.range + light.GetExtentRadius();
            const Vector3 offset = light.position - view.position;
            const float priority = GetPriority(Length(offset), radius);
            const bool isOutsideView = std::any_of(view.frustum.planes.begin(), view.frustum.planes.end(),
                [&](const Plane& plane) { return plane.DistanceTo(light.position) < -radius; });
            if (!isOutsideView) {
                screen_.candidates.push_back({ row, priority });
            }
            if ((std::max)({ std::abs(offset.x), std::abs(offset.y), std::abs(offset.z) }) < kWorldHalfSize + radius) {
                world_.candidates.push_back({ row, priority });
            }
        }
        LimitCandidates(screen_, "画面");
        LimitCandidates(world_, "カメラのまわり");
        if ((screen_.candidates.empty() && world_.candidates.empty()) || !EnsurePipelines()) {
            return;
        }

        const uint32_t tilesX = DivRoundUp(width, kTileSize);
        const uint32_t tilesY = DivRoundUp(height, kTileSize);
        if (!screen_.candidates.empty() && EnsureCells(screen_, tilesX * tilesY * kSliceCount, "LightGrid_ScreenCells")) {
            screen_.set.cells = screen_.cells.srv.Gpu();
            const Matrix4x4& projection = view.projection;
            const float lastDepth = std::clamp(view.farZ, kFirstSliceDepth * 2.0f, kLastSliceDepth);

            LightCounts& screen = screenConstants_;
            screen.gridLightCount = static_cast<uint32_t>(screen_.candidates.size());
            screen.gridSize[0] = tilesX;
            screen.gridSize[1] = tilesY;
            screen.gridSize[2] = kSliceCount;
            screen.gridSliceScale = static_cast<float>(kSliceCount - 2) / std::log2(lastDepth / kFirstSliceDepth);
            screen.gridSliceBias = 1.0f - std::log2(kFirstSliceDepth) * screen.gridSliceScale;
            screen.gridTileScale = { static_cast<float>(width) / static_cast<float>(kTileSize),
                static_cast<float>(height) / static_cast<float>(kTileSize) };
            screen.gridViewZ = { view.viewMatrix.m[0][2], view.viewMatrix.m[1][2], view.viewMatrix.m[2][2],
                view.viewMatrix.m[3][2] };
            screen.gridViewProj = view.viewProjection;

            BuildConstants constants{};
            std::copy_n(screen.gridSize, 3, constants.gridSize);
            constants.tileToNdc = { 2.0f / screen.gridTileScale.x, 2.0f / screen.gridTileScale.y };
            constants.sliceScale = screen.gridSliceScale;
            constants.sliceBias = screen.gridSliceBias;
            constants.projection0 = { projection.m[0][0], projection.m[1][1], projection.m[2][0], projection.m[2][1] };
            constants.projection1 = { projection.m[3][0], projection.m[3][1], projection.m[2][3], projection.m[3][3] };
            constants.farthest = (std::max)(view.farZ, lastDepth) * 1.01f;
            Dispatch(cmdList, screen_, constants, view.viewMatrix, lights);
        }
        if (!world_.candidates.empty()) {
            BuildConstants constants{};
            constants.gridSize[0] = kWorldSize;
            constants.gridSize[1] = kWorldSize;
            constants.gridSize[2] = kWorldSize * kWorldLevels;
            Matrix4x4 toGrid = MathCore::Matrix::Identity();
            toGrid.m[3][0] = -worldCenter_.x;
            toGrid.m[3][1] = -worldCenter_.y;
            toGrid.m[3][2] = -worldCenter_.z;
            Dispatch(cmdList, world_, constants, toGrid, lights);
        }
    }

    void LightGrid::Dispatch(ID3D12GraphicsCommandList* cmdList, Storage& storage, BuildConstants constants,
        const Matrix4x4& toGrid, std::span<const LocalLightData> lights)
    {
        rows_.clear();
        bounds_.clear();
        const auto toGridDirection = [&toGrid](const Vector3& v) {
            return Vector3{ v.x * toGrid.m[0][0] + v.y * toGrid.m[1][0] + v.z * toGrid.m[2][0],
                v.x * toGrid.m[0][1] + v.y * toGrid.m[1][1] + v.z * toGrid.m[2][1],
                v.x * toGrid.m[0][2] + v.y * toGrid.m[1][2] + v.z * toGrid.m[2][2] };
        };
        const Vector3 origin{ toGrid.m[3][0], toGrid.m[3][1], toGrid.m[3][2] };
        for (const Candidate& candidate : storage.candidates) {
            const LocalLightData& light = lights[candidate.row];
            Bounds bounds{};
            bounds.center = toGridDirection(light.position) + origin;
            bounds.radius = light.range + light.GetExtentRadius();
            bounds.direction = toGridDirection(light.direction);
            bounds.cosOuter = light.cosOuter;
            bounds.sinOuter = std::sqrt((std::max)(1.0f - light.cosOuter * light.cosOuter, 0.0f));
            bounds.type = static_cast<uint32_t>(light.GetType());
            rows_.push_back(candidate.row);
            bounds_.push_back(bounds);
        }
        constants.lightCount = storage.bounds.Set(bounds_);
        storage.list.Set(rows_);
        storage.set.lightCount = constants.lightCount;
        storage.set.list = storage.list.Srv();

        Barrier::Transition(cmdList, storage.cells.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        storage.pass.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = storage.pass.bindings;
        binder.Set(table[BuildBind::gLightGridBuild], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[BuildBind::gLightGridBounds], storage.bounds.Srv());
        binder.Set(table[BuildBind::gLightGridCells], storage.cells.uav.Gpu());
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(constants.gridSize[0], kBlockSize), DivRoundUp(constants.gridSize[1], kBlockSize),
            DivRoundUp(constants.gridSize[2], kBlockSize));
        Barrier::Transition(cmdList, storage.cells.resource, kShaderReadState);
    }
}
