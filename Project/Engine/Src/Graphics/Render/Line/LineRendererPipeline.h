#pragma once

#include "Graphics/Render/IRenderer.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Shader/ShaderReflectionBuilder.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/Line/Line.h"
#include "Math/MathCore.h"
#include <d3d12.h>
#include <wrl.h>
#include <memory>
#include <span>
#include <vector>

// 前方宣言
class Camera;


namespace CoreEngine
{

    /// @brief ライン描画用レンダラーパイプライン
    class LineRendererPipeline : public IRenderer {
    public:
        /// @brief ライン頂点データ
        struct LineVertex {
            Vector3 position;
            Vector3 color;
            float alpha;
        };

        /// @brief 1 回のドローで描く頂点の数の上限（線の両端で 2 つなので偶数）
        static constexpr uint32_t kMaxVertexCount = 65536;

        // IRendererインターフェースの実装
        void Initialize(ID3D12Device* device) override;
        void BeginPass(ID3D12GraphicsCommandList* cmdList, BlendMode blendMode) override;
        void EndPass() override;
        RenderPassType GetRenderPassType() const override { return RenderPassType::Line; }
        void SetCamera(const Camera* camera) override;

        /// @brief 初期化（GraphicsCore 付き）
        /// @param dxCommon GraphicsCore
        void Initialize(GraphicsCore* dxCommon);

        /// @brief ラインをバッチに追加
        /// @param line ライン
        void AddLine(const Line& line);

        /// @brief 複数のラインをバッチに追加
        /// @param lines ライン配列
        void AddLines(const std::vector<Line>& lines);

        // ===== ラインソース =====
        // グリッドやコライダーワイヤのような「毎フレーム生成する線」の供給元。
        // EndPass のフラッシュ直前に SubmitLines が呼ばれる（ビューごと・パスのカメラ付き）。
        // 登録した側は寿命が尽きる前に必ず Unregister すること。

        /// @brief ラインソースを登録する
        void RegisterLineSource(class ILineSource* source);

        /// @brief ラインソースの登録を解除する
        void UnregisterLineSource(class ILineSource* source);

    private:
        /// @brief バッチをフラッシュして描画
        void FlushBatch();

        /// @brief バッチをクリア
        void ClearBatch();

        /// @brief 頂点バッファを更新
        /// @param vertices 頂点データ
        void UpdateVertexBuffer(std::span<const LineVertex> vertices);

        /// @brief 今のパイプラインステートで、頂点を上限の数ごとに分けて全部描く
        /// @param vertices 頂点データ
        void DrawVertices(std::span<const LineVertex> vertices);

        /// @brief ラインを描画
        /// @param cmdList コマンドリスト
        /// @param vertexCount 頂点数
        void DrawLines(ID3D12GraphicsCommandList* cmdList, uint32_t vertexCount);

        /// @brief WVP行列を設定
        /// @param view ビュー行列
        /// @param proj プロジェクション行列
        void SetWVPMatrix(const Matrix4x4& view, const Matrix4x4& proj);

        std::unique_ptr<RootSignatureManager> rootSignatureMg_ = std::make_unique<RootSignatureManager>();
        std::unique_ptr<PipelineStateManager> psoMg_ = std::make_unique<PipelineStateManager>();

        // 深度テストを行わない PSO（Line::depthTest == false のライン用）。
        // 骨のデバッグ表示のようにメッシュ内部にある線を隠さず見せるために使う。
        std::unique_ptr<PipelineStateManager> overlayPsoMg_ = std::make_unique<PipelineStateManager>();
        std::unique_ptr<ShaderCompiler> shaderCompiler_ = std::make_unique<ShaderCompiler>();
        std::unique_ptr<ShaderReflectionBuilder> reflectionBuilder_ = std::make_unique<ShaderReflectionBuilder>();

        ID3D12PipelineState* pipelineState_ = nullptr;
        BlendMode currentBlendMode_ = BlendMode::kBlendModeNormal;

        GraphicsCore* dxCommon_ = nullptr;

        // カメラ
        const Camera* camera_ = nullptr;

        // 登録されたラインソース（所有権は持たない。登録側が Unregister する契約）
        std::vector<class ILineSource*> lineSources_;

        // 頂点バッファと WVP は専用リソースを持たず、フラッシュのたびに
        // UploadRing から取る。Line パスは 1 フレーム中に複数回（Scene ビュー /
        // Game ビュー等、パスの実行回数だけ）走るため、1 本を使い回すと
        // **GPU が最初のパスを実行する前に次のパスが上書きしてしまい、
        //   全パスが最後のカメラ・最後の頂点で描かれる**。
        D3D12_VERTEX_BUFFER_VIEW vbView_{};
        D3D12_GPU_VIRTUAL_ADDRESS wvpAddress_ = 0;

        // コマンドリスト（BeginPass/EndPassで使用）
        ID3D12GraphicsCommandList* currentCmdList_ = nullptr;

        // バッチング用
        std::vector<Line> lineBatch_;

        // シェーダーリフレクションデータ
        std::unique_ptr<ShaderReflectionData> reflectionData_;

        /// @brief ルートシグネチャから引いたシェーダーの結線
        BindingTable bindings_;
    };
}
