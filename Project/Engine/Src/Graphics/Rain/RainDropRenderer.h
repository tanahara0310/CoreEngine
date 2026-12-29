#pragma once

#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"

#include <cstdint>
#include <d3d12.h>
#include <memory>

namespace CoreEngine
{
    class GraphicsCore;
    class LightManager;
    class RainMap;
    class ShaderProgramCache;
    struct RainState;
    struct ViewInfo;
    struct WaterSurfaceData;

    /// @brief 雨粒と水はねを描くのに使う物
    struct RainDropInput {
        const RainMap* map = nullptr;                    ///< 屋根の下を除く地図
        const WaterSurfaceData* water = nullptr;         ///< 主の水の状態（水面が無ければ nullptr）
        const LightManager* lights = nullptr;            ///< 雨を照らすライト
        D3D12_GPU_DESCRIPTOR_HANDLE skyIrradianceSH{};   ///< 空の光（SH9）
        float skyLightScale = 0.0f;                      ///< 空の光の倍率（0 = 空の光が無い）
        uint32_t viewHeight = 0;                         ///< 画面の高さ [画素]
    };

    /// @brief 雨粒と、地面で跳ねる水を描く
    /// @details 1 つずつの記録は持たず、番号と時刻から頂点シェーダが位置を計算する。
    class RainDropRenderer
    {
    public:
        /// @brief シェーダとパイプラインを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);

        /// @brief 今の描画先へ描く
        void Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const RainState& state,
            const RainDropInput& input);

    private:
        /// @brief 描く計算 1 つ分
        struct Pipeline {
            RootSignatureManager rootSignature;
            std::unique_ptr<PipelineStateManager> states;
            BindingTable bindings;
        };
        bool CreatePipeline(Pipeline& pipeline, ShaderProgramCache& shaderPrograms, const wchar_t* vertexPath,
            const wchar_t* pixelPath, const char* name);

        GraphicsCore* graphics_ = nullptr;
        Pipeline drops_;
        Pipeline splashes_;
    };
}
