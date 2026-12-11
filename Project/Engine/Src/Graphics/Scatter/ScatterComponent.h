#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Render/GBuffer/GBufferDrawers.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/Scatter/ScatterTypes.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Reflection/Reflect.h"

#include <d3d12.h>
#include <wrl.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;
    class Model;
    class ModelManager;
    class ModelResource;
    class ScatterRenderPipeline;
    class ShaderProgramCache;

    /// @brief 岩や木のモデルを数多く置く（1 個ずつの GameObject にしない）
    /// @details 1 個を 32 バイトの記録で持ち、G バッファの段で GPU が見える個体を選んで
    ///          モデルの頂点シェーダーが読む行列を書き、今のモデルのシェーダーで間接描画する。
    ///          オブジェクトの位置を真ん中にした正方形の範囲に、種類ごとの間隔の格子に 1 つずつ置く
    class ScatterComponent : public IComponent, public IGBufferDrawer {
    public:
        /// @brief 種類の数の上限
        static constexpr size_t kMaxTypes = 64;
        /// @brief 1 つの大量配置に置ける数の上限
        static constexpr size_t kMaxInstances = 4'000'000;

        ScatterComponent();
        ~ScatterComponent() override;

        const char* GetTypeName() const override { return "Scatter"; }

        REFLECT_BEGIN(ScatterComponent, "大量配置")
            REFLECT_JSON(SaveTypesToJson, LoadTypesFromJson)
            REFLECT_PROPERTY(areaSize_, "範囲", p.range = Range(1.0f, 8192.0f, 1.0f),
                p.tooltip = "オブジェクトの位置を真ん中にした正方形の一辺 [m]。この中に置く")
            REFLECT_READONLY_ACCESSOR("instanceCount", "置いた数", GetInstanceCountForDisplay)
        REFLECT_END()

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        void OnDestroy() override;
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;

        void DrawGBuffer(const RenderContext& context) override;

        /// @brief 種類の並びを保存形で書き足す（`types`）
        void SaveTypesToJson(json& parameters) const;

        /// @brief 保存形の種類の並びを読み、起きていれば置き直す
        void LoadTypesFromJson(const json& parameters);

        const std::vector<ScatterType>& GetTypes() const { return types_; }

        /// @brief 種類の並び（変えたら OnTypesEdited を呼ぶ）
        std::vector<ScatterType>& EditTypes() { return types_; }

        /// @brief 種類を変えた後に、モデルを読み直して置き直す
        void OnTypesEdited();

        /// @brief 置き直す
        void Regenerate();

        /// @brief 置いた数
        size_t GetInstanceCount() const { return instances_.size(); }
        int GetInstanceCountForDisplay() const { return static_cast<int>(instances_.size()); }

        /// @brief 置いた記録
        const std::vector<ScatterInstance>& GetInstances() const { return instances_; }

        /// @brief 読めなかったモデルの数
        size_t GetMissingModelCount() const { return missingModels_; }

    private:
        /// @brief 描くモデル 1 つ（種類の中のモデル 1 つ）
        struct Drawable
        {
            uint32_t type = 0;
            std::string path;
            std::unique_ptr<Model> model;
            const ModelResource* resource = nullptr;
            Vector3 boundsCenter{};
            float boundsRadius = 0.0f;
            uint32_t lodCount = 1;
            uint32_t firstBucket = 0;
        };

        /// @brief 間接描画 1 回（モデル・LOD の段・サブメッシュ）
        struct DrawCommand
        {
            uint32_t drawable = 0;
            uint32_t lod = 0;
            uint32_t subMesh = 0;
        };

        /// @brief 種類のモデルを読み直し、描く表を作り直す
        void LoadModels();

        /// @brief 範囲に置き直す
        void Generate();

        /// @brief 記録を GPU へ上げる（前のバッファは GPU が使い終えてから放す）
        void UploadInstances();

        /// @brief 数に合わせて GPU のバッファを用意する
        bool EnsureBuffers(uint32_t bucketCount, uint32_t commandCount);

        /// @brief GPU の初めは UAV のバッファを作る（足りていれば作らない）
        bool EnsureUavBuffer(GpuResource& buffer, uint64_t bytes, D3D12_RESOURCE_STATES state, const wchar_t* name);

        /// @brief バッファを GPU が使い終えてから放す
        void ReleaseBuffer(GpuResource& buffer);
        void ReleaseGpu();

        std::vector<ScatterType> types_;
        float areaSize_ = 100.0f;

        std::vector<ScatterInstance> instances_;
        std::vector<Drawable> drawables_;
        std::vector<uint32_t> typeFirstDrawable_;
        std::vector<uint32_t> typeDrawableCount_;
        std::vector<DrawCommand> commands_;
        uint32_t bucketCount_ = 0;
        size_t missingModels_ = 0;
        Vector3 generatedOrigin_{};

        GraphicsCore* graphics_ = nullptr;
        ModelManager* modelManager_ = nullptr;
        ShaderProgramCache* shaders_ = nullptr;
        std::shared_ptr<ScatterRenderPipeline> pipeline_;
        bool pipelineFailed_ = false;

        Microsoft::WRL::ComPtr<ID3D12Resource> instanceBuffer_;
        bool instancesDirty_ = true;
        GpuResource counts_;
        GpuResource offsets_;
        GpuResource visible_;
        GpuResource args_;
        GpuResource matrices_;
        uint32_t matrixCapacity_ = 0;

        Matrix4x4 prevViewProjection_{};
        uint64_t prevViewFrame_ = UINT64_MAX;

        bool awake_ = false;
        bool registered_ = false;
    };
}
