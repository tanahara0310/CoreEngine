#pragma once

#include "RenderPass.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Math/Vector/Vector4.h"

namespace CoreEngine{

    class Camera;

    /// @brief ビューのカメラから、物も空も映っていない画素の色（リニア）を決める
    Vector4 ResolveViewBackgroundColor(const Camera* camera);

    /// @brief GBuffer の内容を元にライティングを行う描画パス
    /// Deferred Rendering のライティングパスに相当。GBufferPass の後に実行される。
    class DeferredLightingPass : public RenderPass {
    public:
        DeferredLightingPass() = default;
        ~DeferredLightingPass() override = default;

        /// @brief パス名を取得
        /// @return パス名
        const char* GetName() const override { return "DeferredLighting"; }

        /// @brief パスの実行
        /// @param context レンダリングコンテキスト
        void Execute(const RenderContext& context) override;

        /// @brief パスのセットアップ（リソース準備など）
        /// @param context レンダリングコンテキスト
        void Setup(const RenderContext& context) override;

        /// @brief Read / Write リソースを自己宣言する（SSAO / RTShadow は View 設定で分岐）
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;

        /// @brief View の SceneColor ターゲット名を出力先へ反映する
        void ConfigureForView(const RenderContext& context) override;

        /// @brief 出力先レンダーターゲット名を設定
        /// @param name レンダーターゲット名（RenderTargetManager に登録されている名前を指定）
        void SetRenderTargetName(const std::string& name) { targetName_ = name; }

    private:
        std::string targetName_ = RenderTargetNames::SceneColor;
    };
}
