#pragma once

#include "RenderPassType.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Math/Vector/Vector3.h"
#include <cstddef>
#include <cstdint>
#include <optional>

namespace CoreEngine
{
    class GameObject;
    class IRenderableComponent;

    enum class RenderItemKind {
        Default,
        SkyBox,
        Transparent,
        WaterSurface,
    };

    /// @brief 描画キューへ積む 1 件（対象オブジェクトと、どのパス・ブレンド・順序で描くか）
    struct RenderItem {
        GameObject* object = nullptr;
        RenderItemKind kind = RenderItemKind::Default;
        RenderPassType passType = RenderPassType::Invalid;
        BlendMode blendMode = BlendMode::kBlendModeNone;
        int sortingLayer = 0;
        int orderInLayer = 0;
        int sortKey = 0;
        bool receivesLight = false; ///< 板ポリの粒が、シーンのライトを受けるか
        float viewDepth = 0.0f;  ///< 半透明キューの並べ替えに使う、カメラの前方への距離
        std::optional<int> renderOrderOverride;
        size_t registrationOrder = 0;

        /// 番号つきの項目を描く部品（nullptr ならオブジェクトの描画部品を全部描く）
        IRenderableComponent* renderable = nullptr;
        uint32_t renderIndex = 0;          ///< renderable の何番目の項目か
        std::optional<Vector3> sortPosition; ///< 奥行きを測る位置（無ければオブジェクトの位置）
        RenderPassType sortPassType = RenderPassType::Invalid; ///< 並べる順をこのパスの優先度で決める（Invalid なら passType）
    };
}
