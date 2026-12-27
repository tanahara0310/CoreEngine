#pragma once

#include "Graphics/Material/RevisionedPipelineCache.h"
#include "Graphics/Material/ShaderMaterialPipeline.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/Pipeline/TwoSidedPipelineStates.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/RootSignature/RootSlot.h"
#include "Graphics/Shader/ShaderBindingContract.h"

#include <d3d12.h>
#include <dxcapi.h>
#include <wrl.h>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class RootSignatureConfig;
    class ShaderCompiler;
    class ShaderReflectionBuilder;

    /// @brief 3D モデルのマテリアルを描けないときに使うシェーダ（マゼンタ）
    inline constexpr const char* kErrorSurfaceShader = "Engine/Assets/Shaders/Object/ErrorSurface.Surface.hlsl";

    /// @brief まわりの物を映す半透明の物の前方描画のシェーダ（ピクセルシェーダの中でレイを撃つ）
    inline constexpr const char* kRayReflectionSurfaceShader = "Engine/Assets/Shaders/Object/RayReflection.Surface.hlsl";

    /// @brief ピクセルシェーダの形式
    enum class SurfacePixelProfile : uint8_t
    {
        Standard,   ///< ps_6_0
        RayTracing, ///< ps_6_6（レイを撃ち、リソースをヒープの番号で引く。ルートシグネチャもそれに合わせる）
    };

    /// @brief ピクセルシェーダの形式の、コンパイラに渡す名前
    inline constexpr const wchar_t* ToShaderProfile(SurfacePixelProfile profile)
    {
        return profile == SurfacePixelProfile::RayTracing ? L"ps_6_6" : L"ps_6_0";
    }

    /// @brief 3D モデルのマテリアルの 1 通りの頂点シェーダとピクセルシェーダの入口
    struct SurfaceMaterialStage
    {
        const char* vertexShader;
        const wchar_t* entryPoint;
        const char* debugName;
    };

    /// @brief 自分の頂点シェーダを持つシェーダの頂点シェーダの入口（`ModelSurface.hlsli`）
    inline constexpr const wchar_t* kSurfaceStaticVertexEntry = L"SurfaceStaticVertexMain";
    inline constexpr const wchar_t* kSurfaceSkinnedVertexEntry = L"SurfaceSkinnedVertexMain";

    /// @brief 頂点の関数を持つシェーダの、レイトレの影の形を作るコンピュートシェーダの入口
    inline constexpr const wchar_t* kSurfaceDeformEntry = L"SurfaceDeformMain";

    /// @brief シェーダーグラフの Main Preview の頂点シェーダとピクセルシェーダの入口（`ModelSurface.hlsli`）
    inline constexpr const wchar_t* kSurfacePreviewVertexEntry = L"SurfacePreviewVertexMain";
    inline constexpr const wchar_t* kSurfacePreviewPixelEntry = L"SurfacePreviewMain";

    /// @brief 3D モデルのマテリアルのルートシグネチャの差し方（CBV はルート・SRV は表・インスタンスはルート SRV・
    ///        頂点アニメーションはルート定数・サンプラーは固定）
    RootSignatureConfig MakeSurfaceMaterialRootSignatureConfig();

    /// @brief シェーダの文字に `#define SURFACE_VERTEX` の行があるか
    bool SurfaceShaderTextHasVertexFunction(std::string_view text);

    /// @brief シェーダのファイルに `#define SURFACE_VERTEX` の行があるか（読めなければ false）
    bool SurfaceShaderHasVertexFunction(const std::string& shaderPath);

    /// @brief シェーダの文字に、自分の頂点シェーダを持つ `#define`（`SURFACE_VERTEX`・`SURFACE_OBJECT_SPACE`・
    ///        `SURFACE_VERTEX_COLOR` のどれか）の行があるか
    bool SurfaceShaderTextHasOwnVertexShader(std::string_view text);

    /// @brief シェーダのファイルが自分の頂点シェーダを持つか（読めなければ false）
    bool SurfaceShaderHasOwnVertexShader(const std::string& shaderPath);

    /// @brief GBuffer・GBuffer（スキン）・前方描画・前方描画（スキン）の順
    inline constexpr SurfaceMaterialStage kSurfaceMaterialStages[] = {
        { "Engine/Assets/Shaders/Object/GBuffer.VS.hlsl", L"GBufferMain", "SurfaceGBuffer" },
        { "Engine/Assets/Shaders/Skinning/GBufferSkinning.VS.hlsl", L"GBufferMovingMain", "SurfaceGBufferSkinned" },
        { "Engine/Assets/Shaders/Object/Object3d.VS.hlsl", L"ForwardMain", "SurfaceForward" },
        { "Engine/Assets/Shaders/Skinning/SkinningObject3d.VS.hlsl", L"ForwardMain", "SurfaceForwardSkinned" },
    };

    /// @brief 3D モデルのマテリアルの 1 通り（静的かスキンか・GBuffer か前方描画か）のルートシグネチャと PSO
    struct SurfaceMaterialVariant
    {
        std::unique_ptr<RootSignatureManager> rootSignature;
        std::unique_ptr<PipelineStateManager> pipelineStates;
        std::unique_ptr<TwoSidedPipelineStates> twoSidedPipelineStates; ///< 裏の面も描く PSO（使うときに組む）
        const MaterialParamLayout* layout = nullptr; ///< 持ち主のパイプラインの値の並び
        BindingTable modelBindings;                  ///< モデル描画の共通のリソース（`ModelBind::kCustom`）
        RootSlot paramsSlot;                         ///< マテリアルの値（b10）
        std::vector<RootSlot> textureSlots;          ///< `layout->textures` と同じ並び（このパスで使わないものは無効）

        ID3D12RootSignature* GetRootSignature() const;

        /// @param twoSided 裏の面も描くか（その PSO を組めなければ片面のものを返す）
        ID3D12PipelineState* GetPipelineState(BlendMode mode, bool twoSided = false) const;
    };

    /// @brief 頂点の関数を持つシェーダの、レイトレの影の形を作るコンピュートシェーダ（`SurfaceDeformMain`）
    struct SurfaceDeformVariant
    {
        std::unique_ptr<RootSignatureManager> rootSignature;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
        const MaterialParamLayout* layout = nullptr; ///< 持ち主のパイプラインの値の並び
        BindingTable bindings;                       ///< `VertexAnimationDeformBind` の並び
        RootSlot mainTextureSlot;                    ///< モデルのベースカラーのテクスチャ（`gTexture`。読まなければ無効）
        RootSlot vertexColorSlot;                    ///< モデルの頂点の色（`gVertexColors`。読まなければ無効）
        RootSlot paramsSlot;                         ///< マテリアルの値（b10）
        std::vector<RootSlot> textureSlots;          ///< `layout->textures` と同じ並び（使わないものは無効）
    };

    /// @brief 3D モデルのマテリアルのシェーダ（`名前.Surface.hlsl`）で組んだパイプライン
    /// @details 静的なモデルとスキンのモデル、GBuffer（不透明）と前方描画（ブレンドあり）の 4 通りがあり、
    ///          使うときに初めて組む。値の並びは b10 の定数バッファ、テクスチャは t11 から読む。
    ///          頂点の関数・物体の空間・頂点の色を使うシェーダは、頂点シェーダも同じファイルの入口から作る
    ///          （使わなければエンジンの頂点シェーダ）。
    class SurfaceMaterialPipeline
    {
    public:
        /// @brief 描くパス
        enum class Pass : uint8_t { GBuffer, Forward };

        SurfaceMaterialPipeline(ID3D12Device* device, ShaderCompiler& compiler,
            ShaderReflectionBuilder& reflectionBuilder, std::string shaderPath,
            SurfacePixelProfile pixelProfile = SurfacePixelProfile::Standard);
        ~SurfaceMaterialPipeline();

        SurfaceMaterialPipeline(const SurfaceMaterialPipeline&) = delete;
        SurfaceMaterialPipeline& operator=(const SurfaceMaterialPipeline&) = delete;

        /// @brief 静的なモデルの GBuffer を組み、値の並びを読む
        /// @return 組めなければ false
        bool Build();

        /// @brief 前のパイプラインで組もうとした組み合わせを先に組む
        /// @return 全部組めたら true
        bool BuildVariantsUsedBy(const SurfaceMaterialPipeline& previous);

        /// @brief 組み合わせを引く（初めてなら組む。組めなかった組み合わせは組み直さない）
        /// @return 組めなければ nullptr
        const SurfaceMaterialVariant* GetVariant(Pass pass, bool skinned);

        /// @brief 値の並び（Build の後）
        const MaterialParamLayout& GetLayout() const { return layout_; }

        const std::string& GetShaderPath() const { return shaderPath_; }

        /// @brief 頂点の関数（`#define SURFACE_VERTEX`）を持つか
        bool HasVertexFunction() const { return hasVertexFunction_; }

        /// @brief 自分の頂点シェーダを持つか（頂点の関数・物体の空間・頂点の色のどれかを使う）
        bool HasOwnVertexShader() const { return hasOwnVertexShader_; }

        /// @brief レイトレの影の形を作るコンピュートシェーダを引く（初めてなら組む）
        /// @return 頂点の関数が無いか、組めなければ nullptr
        const SurfaceDeformVariant* GetDeformVariant();

    private:
        static constexpr size_t kVariantCount = 4;

        static size_t VariantIndex(Pass pass, bool skinned);

        /// @brief 1 通りを組む
        bool BuildVariant(Pass pass, bool skinned);

        /// @brief ピクセルシェーダを入口を選んでコンパイルする（前方描画は静的とスキンで同じものを使う）
        Microsoft::WRL::ComPtr<IDxcBlob> CompilePixelShader(Pass pass, bool skinned, std::string& error);

        /// @brief 頂点シェーダをコンパイルする（自分の頂点シェーダを持てば自分のファイルの入口・GBuffer と前方描画で同じもの）
        Microsoft::WRL::ComPtr<IDxcBlob> CompileVertexShader(Pass pass, bool skinned, std::string& error);

        /// @brief レイトレの影の形を作るコンピュートシェーダを組む
        bool BuildDeformVariant();

        ID3D12Device* device_ = nullptr;
        ShaderCompiler* compiler_ = nullptr;
        ShaderReflectionBuilder* reflectionBuilder_ = nullptr;
        std::string shaderPath_;
        SurfacePixelProfile pixelProfile_ = SurfacePixelProfile::Standard;
        MaterialParamLayout layout_;
        std::array<std::unique_ptr<SurfaceMaterialVariant>, kVariantCount> variants_;
        std::array<bool, kVariantCount> attempted_{};
        Microsoft::WRL::ComPtr<IDxcBlob> forwardPixelShader_;
        bool hasVertexFunction_ = false;
        bool hasOwnVertexShader_ = false;
        std::array<Microsoft::WRL::ComPtr<IDxcBlob>, 2> ownVertexShaders_; ///< 自分の頂点シェーダを持つときの静的・スキン
        std::unique_ptr<SurfaceDeformVariant> deform_;
        bool deformAttempted_ = false;
    };

    /// @brief 3D モデルのマテリアルのシェーダごとにパイプラインを 1 つずつ持つ
    /// @details シェーダのファイルが変わったら（`ShaderMaterialLibrary` の番号が進んだら）組み直す。
    ///          組み直しに失敗したら、次に組み直せるまで nullptr を返す。
    ///          組み直した古いパイプラインは、記録中のフレームの GPU 作業が終わってから捨てる。
    ///          返したポインタは組み直したフレームの終わりまで使えるので、フレームをまたいで持つ側は
    ///          `ShaderMaterialLibrary` の番号が進んだら、使う前に引き直す。
    class SurfaceMaterialPipelineCache
    {
    public:
        /// @param graphics パイプラインを作るデバイスと、古いパイプラインを預ける遅延解放のキューの持ち主
        SurfaceMaterialPipelineCache(GraphicsCore& graphics, ShaderCompiler& compiler, ShaderReflectionBuilder& reflectionBuilder);
        ~SurfaceMaterialPipelineCache();

        /// @brief シェーダのパイプラインを引く（無ければ組む）
        /// @return 組めなければ nullptr
        SurfaceMaterialPipeline* Get(const std::string& shaderPath);

        /// @brief 描けないときのパイプライン（マゼンタ）
        SurfaceMaterialPipeline* GetError() { return Get(kErrorSurfaceShader); }

    private:
        GraphicsCore* graphics_ = nullptr;
        ShaderCompiler* compiler_ = nullptr;
        ShaderReflectionBuilder* reflectionBuilder_ = nullptr;
        RevisionedPipelineCache<SurfaceMaterialPipeline> pipelines_;
    };
}
