#pragma once
#include "RenderPass.h"
#include "Graphics/Upscaling/RayReconstructionGuides.h"
#include <string>

namespace CoreEngine
{
    /// @brief 小さく描いたシーンの絵を、画面の大きさへ直すパス
    /// @details トーンマップ前の HDR 空間で動く。前の絵を重ねる方式では TAA の代わりになる。
    class UpscalePass final : public RenderPass {
    public:
        const char* GetName() const override { return "UpscalePass"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;

        /// @brief GameView のみ実行する
        bool IsEnabledForView(const RenderViewSettings& view) const override {
            return view.viewType == RenderViewType::GameView;
        }

        void Execute(const RenderContext& context) override;

        /// @brief このフレームで画面の大きさへ直すか
        static bool IsActive(const RenderContext& context);

        /// @brief 前フレームのシーンの絵を控えておくか（確かめの表示だけが使う）
        static bool WantsPreviousColor();

        /// @brief 入力の論理リソース名を設定する（RenderPipeline が Graph 構築時に呼ぶ）
        void SetInputResourceName(const std::string& name) { inputResourceName_ = name; }

    private:
        /// @brief 今のシーンの絵を、次のフレームのために控える
        void KeepColorForNextFrame(const RenderContext& context) const;

        /// @brief ざらつき取りを DLSS に任せるときの、手がかりの元の絵を集める（そろわなければ view を空にする）
        static void SetGuideInput(const RenderContext& context, RayReconstructionGuides::Input& guides);

        std::string inputResourceName_ = FrameBlackboard::SceneColor;
    };
}
