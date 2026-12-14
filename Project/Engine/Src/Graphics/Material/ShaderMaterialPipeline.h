#pragma once

#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/RootSignature/RootSlot.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Material/RevisionedPipelineCache.h"
#include "Graphics/Material/ShaderMaterial.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Math/MathCore.h"

#include <d3d12.h>
#include <dxcapi.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderCompiler;
    class ShaderReflectionBuilder;

    /// @brief .mat で頂点シェーダを指定しないときに使う頂点シェーダ
    inline constexpr const char* kStandardMaterialVertexShader = "Engine/Assets/Shaders/Sprite/SpriteMaterial.VS.hlsl";

    /// @brief 描くたびにエンジンがマテリアルのシェーダへ渡す値（`SpriteMaterial.hlsli` の `gSpriteDraw`）
    struct SpriteDrawData
    {
        Vector4 color = { 1.0f, 1.0f, 1.0f, 1.0f };
        Matrix4x4 uvTransform = MathCore::Matrix::Identity();
        Vector2 textureSize = { 1.0f, 1.0f };
        float time = 0.0f;
        float unscaledTime = 0.0f;
        float deltaTime = 0.0f;
        uint32_t filterMode = 0;
        Vector2 padding = { 0.0f, 0.0f };
    };

    static constexpr Cb::Field kSpriteDrawDataFields[] = {
        CB_FIELD(SpriteDrawData, color), CB_FIELD(SpriteDrawData, uvTransform),
        CB_FIELD(SpriteDrawData, textureSize), CB_FIELD(SpriteDrawData, time),
        CB_FIELD(SpriteDrawData, unscaledTime), CB_FIELD(SpriteDrawData, deltaTime),
        CB_FIELD(SpriteDrawData, filterMode), CB_FIELD(SpriteDrawData, padding),
    };
    CB_VERIFY_LAYOUT(SpriteDrawData, kSpriteDrawDataFields);
    CB_BIND_HLSL(SpriteDrawData, kSpriteDrawDataFields, "gSpriteDraw");

    /// @brief マテリアルの値の項目 1 つ（シェーダの定数バッファから読む）
    struct MaterialParamField
    {
        /// @brief 数の種類
        enum class Kind { Float, Int, Uint, Bool };

        std::string name;
        Kind kind = Kind::Float;
        uint32_t offset = 0;     ///< 定数バッファの先頭からのバイト数
        uint32_t components = 1; ///< 1〜4
        uint32_t elements = 0;   ///< 配列の要素数（配列でなければ 0）
    };

    /// @brief マテリアルの値の並び（シェーダの b0 の定数バッファ）
    struct MaterialParamLayout
    {
        std::string bufferName;  ///< 定数バッファの名前（ルートパラメータを引く名前）
        uint32_t size = 0;       ///< 定数バッファの大きさ（バイト。無ければ 0）
        std::vector<MaterialParamField> fields;
        std::vector<std::string> textures; ///< `gTexture` 以外のテクスチャの名前

        /// @brief 名前で項目を引く（無ければ nullptr）
        const MaterialParamField* Find(std::string_view name) const;
    };

    /// @brief 名前で値を引く関数（無ければ nullptr を返す）
    using MaterialValueLookup = std::function<const MaterialNumbers*(std::string_view)>;

    /// @brief マテリアルの値とテクスチャを置くレジスタ
    struct MaterialParamRegisters
    {
        uint32_t params = 0;       ///< 値の定数バッファ（space0）
        uint32_t firstTexture = 0; ///< これより後ろ（space0）のテクスチャだけを値として扱う
    };

    /// @brief スプライト・UI 画像・ポストエフェクトのマテリアル（値は b0・テクスチャは `gTexture` 以外の全部）
    inline constexpr MaterialParamRegisters kSpriteMaterialRegisters{ 0, 0 };
    /// @brief 3D モデルのマテリアル（`ModelSurface.hlsli`。値は b10・テクスチャは t11 から）
    inline constexpr MaterialParamRegisters kSurfaceMaterialRegisters{ 10, 11 };

    /// @brief シェーダから値の並び（値の定数バッファ）と、`gTexture` 以外のテクスチャの名前を読む
    /// @details すでに並びがあれば足りないテクスチャだけを足す（頂点シェーダとピクセルシェーダを続けて読む）。
    void ReadMaterialParamLayout(IDxcUtils* utils, IDxcBlob* blob, MaterialParamLayout& layout, const std::string& shaderName,
        const MaterialParamRegisters& registers = kSpriteMaterialRegisters);

    /// @brief 値を定数バッファの並びに詰める（引けない項目は 0）
    void PackMaterialParams(const MaterialParamLayout& layout, const MaterialValueLookup& find, std::vector<uint8_t>& out);

    /// @brief マテリアルのシェーダで組んだパイプライン（ブレンドごとの PSO とルートシグネチャ）
    class ShaderMaterialPipeline
    {
    public:
        /// @brief 描き先ごとの違い
        struct Target
        {
            const char* debugName = "SpriteMaterial";
            bool depthTest = true; ///< スプライトは奥行きで隠れる・UI は隠れない
            MaterialParamRegisters registers = kSpriteMaterialRegisters; ///< 値とテクスチャのレジスタ
        };

        /// @brief シェーダをコンパイルして組む
        /// @param pixelShaderPath ピクセルシェーダ（`main`）
        /// @param vertexShaderPath 頂点シェーダ（`main`。空なら標準）
        /// @return 組めなければ false
        bool Build(ID3D12Device* device, ShaderCompiler& compiler, ShaderReflectionBuilder& reflectionBuilder,
            const std::string& pixelShaderPath, const std::string& vertexShaderPath, const Target& target);

        /// @brief コンパイル済みのシェーダで組む
        /// @param name ログとリフレクションに出す名前（ピクセルシェーダのパスなど）
        /// @return 組めなければ false
        bool BuildFromBlobs(ID3D12Device* device, IDxcUtils* utils, ShaderReflectionBuilder& reflectionBuilder,
            IDxcBlob* vertexBlob, IDxcBlob* pixelBlob, const std::string& name, const Target& target);

        ID3D12PipelineState* GetPipelineState(BlendMode mode) const;
        ID3D12RootSignature* GetRootSignature() const;

        const MaterialParamLayout& GetLayout() const { return layout_; }

        RootSlot GetTransformSlot() const { return transformSlot_; }
        RootSlot GetDrawSlot() const { return drawSlot_; }
        RootSlot GetTextureSlot() const { return textureSlot_; }
        RootSlot GetParamsSlot() const { return paramsSlot_; }
        /// @brief 画面の深度（`gSceneDepthTexture`。読まなければ無効）
        RootSlot GetSceneDepthSlot() const { return sceneDepthSlot_; }
        /// @brief 深度を直す値（`gSceneDepthParams`。読まなければ無効）
        RootSlot GetSceneDepthParamsSlot() const { return sceneDepthParamsSlot_; }
        /// @brief 画面の色（`gSceneColorTexture`。読まなければ無効）
        RootSlot GetSceneColorSlot() const { return sceneColorSlot_; }
        /// @brief `GetLayout().textures` と同じ並びのルートパラメータ
        const std::vector<RootSlot>& GetExtraTextureSlots() const { return extraTextureSlots_; }

    private:
        std::unique_ptr<RootSignatureManager> rootSignature_;
        std::unique_ptr<PipelineStateManager> pipelineStates_;
        MaterialParamLayout layout_;
        RootSlot transformSlot_;
        RootSlot drawSlot_;
        RootSlot textureSlot_;
        RootSlot paramsSlot_;
        RootSlot sceneDepthSlot_;
        RootSlot sceneDepthParamsSlot_;
        RootSlot sceneColorSlot_;
        std::vector<RootSlot> extraTextureSlots_;
    };

    /// @brief マテリアルのシェーダの組み合わせごとにパイプラインを 1 つずつ持つ
    /// @details シェーダのファイルが変わったら（`ShaderMaterialLibrary` の番号が進んだら）組み直す。
    ///          組み直しに失敗したら、次に組み直せるまで nullptr を返す。
    ///          組み直した古いパイプラインは、記録中のフレームの GPU 作業が終わってから捨てる
    ///          （返したポインタは、組み直したフレームの終わりまで使える）。
    class ShaderMaterialPipelineCache
    {
    public:
        explicit ShaderMaterialPipelineCache(ShaderMaterialPipeline::Target target) : target_(target) {}

        /// @brief マテリアルのシェーダのパイプラインを引く（無ければ組む）
        /// @param graphics パイプラインを作るデバイスと、古いパイプラインを預ける遅延解放のキューの持ち主
        /// @return 組めなければ nullptr
        const ShaderMaterialPipeline* Get(GraphicsCore& graphics, ShaderCompiler& compiler,
            ShaderReflectionBuilder& reflectionBuilder, const ShaderMaterial& material);

    private:
        ShaderMaterialPipeline::Target target_;
        RevisionedPipelineCache<ShaderMaterialPipeline> pipelines_;
    };
}
