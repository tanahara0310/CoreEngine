#pragma once

#ifdef CORE_EDITOR

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

#include "Math/Frustum.h"
#include "Math/Matrix/Matrix4x4.h"

namespace CoreEngine
{
    class Camera;
    class GameObject;
    class GameObjectManager;
    class GraphicsCore;
    class Model;
    class RenderTarget;
    class RenderTargetManager;
    class SceneDepth;
    struct RenderContext;
}

namespace CoreEngine::Editor
{
    /// @brief シーンビューで選んでいる物（子も含む）の縁を線で囲んだ絵を作る
    /// @details 選んだ物の形を型抜きの絵へ描き、ポストエフェクトの最終出力へ縁の線を重ねて別の絵へ書く。物に隠れた所の線は薄く描く。
    class SceneSelectionOutline
    {
    public:
        /// @brief ルートシグネチャと PSO を作る
        void Initialize(GraphicsCore& graphics);

        /// @brief GPU のオブジェクトを放す
        void Finalize();

        /// @brief 今フレームのカメラの行列・シーンの深度・描画先の管理を控える（描画の工程より前に呼ぶ）
        void BeginFrame(const RenderContext& context);

        /// @brief 選んでいる物の縁を重ねた絵を作るコマンドを積む（描画の工程の後に呼ぶ）
        /// @details 絵を作ったときは、積み終えたら描画先をバックバッファへ戻す。
        /// @param cmdList 積み先（シーンを描いたのと同じコマンドリスト）
        /// @param selected 選んでいる物（nullptr なら何もしない）
        /// @param objects 子をたどる一覧（nullptr なら選んだ物だけ）
        /// @param displayedWidth その絵を画面に出す幅 [px]（線の太さを画面のピクセルで揃える。0 なら絵のピクセルのまま）
        /// @return 絵を作ったら true（GetOutputHandle で引ける）
        bool Record(ID3D12GraphicsCommandList* cmdList, const GameObject* selected, const GameObjectManager* objects,
            float displayedWidth);

        /// @brief Record が作った絵の SRV（作っていなければ ptr が 0）
        D3D12_GPU_DESCRIPTOR_HANDLE GetOutputHandle() const { return outputHandle_; }

    private:
        /// @brief 型抜きの絵へ描く 1 つのモデル
        struct MaskDraw
        {
            Model* model = nullptr;
            Matrix4x4 world{};
            uint32_t lodIndex = 0;
            D3D12_VERTEX_BUFFER_VIEW vertexBuffer{};
        };

        /// @brief 選んだ物と子のうち、今フレームに描かれるメッシュを集める
        std::vector<MaskDraw> CollectMaskDraws(const GameObject& selected, const GameObjectManager* objects) const;

        /// @brief 物を描いた画素を R に、そのうちシーンの深度より手前の画素を G に書く
        void RecordMask(ID3D12GraphicsCommandList* cmdList, RenderTarget& mask, const std::vector<MaskDraw>& draws);

        /// @brief シーンの絵を写し、型抜きの外側の縁へ線を重ねる
        void RecordComposite(ID3D12GraphicsCommandList* cmdList, RenderTarget& scene, RenderTarget& mask,
            RenderTarget& output, float displayedWidth);

        Microsoft::WRL::ComPtr<ID3D12RootSignature> maskRootSignature_;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> maskPipeline_;
        Microsoft::WRL::ComPtr<ID3D12RootSignature> compositeRootSignature_;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> compositePipeline_;

        RenderTargetManager* targets_ = nullptr;
        SceneDepth* sceneDepth_ = nullptr;
        const Camera* camera_ = nullptr;
        Matrix4x4 viewProjection_{}; ///< TAA のジッタを含まない
        Frustum frustum_{};
        float nearZ_ = 0.1f;
        float farZ_ = 1000.0f;
        bool orthographic_ = false;
        bool frameValid_ = false;
        D3D12_GPU_DESCRIPTOR_HANDLE outputHandle_{};
    };
}

#endif // CORE_EDITOR
