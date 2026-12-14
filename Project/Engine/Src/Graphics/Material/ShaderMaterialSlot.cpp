#include "pch.h"
#include "ShaderMaterialSlot.h"

#include "Graphics/Material/ShaderMaterialLibrary.h"
#include "Graphics/Material/ShaderMaterialPipeline.h"
#include "Graphics/Material/SurfaceMaterialPipeline.h"
#include "Graphics/Render/Particle/ParticleMaterialPipeline.h"
#include "Graphics/RHI/Resource/UploadRing.h"

#include <algorithm>

namespace CoreEngine
{
    namespace
    {
        /// @brief テクスチャを指していないときに差す白
        constexpr const char* kWhiteTexture = "white1x1.png";
    }

    bool ShaderMaterialSlot::SetAsset(const Reflection::AssetRefValue& value)
    {
        if (value == asset_.GetValue()) {
            return false;
        }
        asset_.SetValue(value);
        material_.reset();
        packedMaterial_ = nullptr;
        return true;
    }

    void ShaderMaterialSlot::Resolve()
    {
        material_ = asset_.IsSet() ? ShaderMaterialLibrary::GetInstance().Get(asset_.GetPath()) : nullptr;
        packedMaterial_ = nullptr;

        TextureManager& textures = TextureManager::GetInstance();
        if (material_ && whiteTexture_.gpuHandle.ptr == 0 && textures.IsInitialized()) {
            whiteTexture_ = textures.Load(kWhiteTexture);
        }
    }

    void ShaderMaterialSlot::SetNumbers(std::string_view name, std::span<const float> numbers)
    {
        if (name.empty() || numbers.empty()) {
            return;
        }
        const size_t count = (std::min)(numbers.size(), static_cast<size_t>(4));
        MaterialNumbers value(numbers.begin(), numbers.begin() + static_cast<std::ptrdiff_t>(count));
        const auto found = overrideValues_.find(name);
        if (found != overrideValues_.end()) {
            if (found->second == value) {
                return;
            }
            found->second = std::move(value);
        } else {
            overrideValues_.emplace(std::string(name), std::move(value));
        }
        ++overridesRevision_;
    }

    void ShaderMaterialSlot::SetTexture(std::string_view name, const std::string& path)
    {
        if (name.empty()) {
            return;
        }
        const auto found = overrideTextures_.find(name);
        if (path.empty()) {
            if (found != overrideTextures_.end()) {
                overrideTextures_.erase(found);
            }
            return;
        }
        overrideTextures_[std::string(name)] = LoadMaterialTexture(MaterialTexture{ path, false });
    }

    void ShaderMaterialSlot::ClearOverrides()
    {
        if (!overrideValues_.empty()) {
            overrideValues_.clear();
            ++overridesRevision_;
        }
        overrideTextures_.clear();
    }

    const MaterialNumbers* ShaderMaterialSlot::FindNumbers(std::string_view name) const
    {
        if (const auto found = overrideValues_.find(name); found != overrideValues_.end()) {
            return &found->second;
        }
        return material_ ? material_->FindNumbers(name) : nullptr;
    }

    void ShaderMaterialSlot::Pack(const MaterialParamLayout& layout)
    {
        const uint64_t materialRevision = material_ ? material_->GetRevision() : 0;
        if (packedLayout_ == &layout && packedMaterial_ == material_.get()
            && packedMaterialRevision_ == materialRevision && packedOverridesRevision_ == overridesRevision_
            && packed_.size() == layout.size) {
            return;
        }
        packedLayout_ = &layout;
        packedMaterial_ = material_.get();
        packedMaterialRevision_ = materialRevision;
        packedOverridesRevision_ = overridesRevision_;

        PackMaterialParams(layout, [this](std::string_view name) { return FindNumbers(name); }, packed_);
    }

    D3D12_GPU_DESCRIPTOR_HANDLE ShaderMaterialSlot::GetWhiteTexture()
    {
        return whiteTexture_.gpuHandle;
    }

    bool ShaderMaterialSlot::BindParams(ID3D12GraphicsCommandList* commandList, const MaterialParamLayout& layout,
        RootSlot paramsSlot, std::span<const RootSlot> textureSlots, UploadRing& uploadRing, bool compute)
    {
        // 足りないテクスチャを白で埋められないなら描かない（差していない表はデバッグレイヤーが止める）
        const size_t textureCount = (std::min)(textureSlots.size(), layout.textures.size());
        std::vector<D3D12_GPU_DESCRIPTOR_HANDLE> textures(textureCount);
        for (size_t index = 0; index < textureCount; ++index) {
            if (!textureSlots[index].IsValid()) {
                continue;
            }
            const std::string& name = layout.textures[index];
            D3D12_GPU_DESCRIPTOR_HANDLE handle{};
            if (const auto found = overrideTextures_.find(name); found != overrideTextures_.end()) {
                handle = found->second.gpuHandle;
            } else if (const TextureManager::LoadedTexture* loaded =
                           material_ ? material_->FindLoadedTexture(name) : nullptr) {
                handle = loaded->gpuHandle;
            }
            if (handle.ptr == 0) {
                handle = GetWhiteTexture();
            }
            if (handle.ptr == 0) {
                return false;
            }
            textures[index] = handle;
        }

        if (paramsSlot.IsValid() && layout.size > 0) {
            Pack(layout);
            const D3D12_GPU_VIRTUAL_ADDRESS params =
                uploadRing.AllocateConstants(packed_.data(), static_cast<uint32_t>(packed_.size()));
            if (params == 0) {
                return false;
            }
            if (compute) {
                commandList->SetComputeRootConstantBufferView(paramsSlot.index, params);
            } else {
                commandList->SetGraphicsRootConstantBufferView(paramsSlot.index, params);
            }
        }
        for (size_t index = 0; index < textureCount; ++index) {
            if (textures[index].ptr == 0) {
                continue;
            }
            if (compute) {
                commandList->SetComputeRootDescriptorTable(textureSlots[index].index, textures[index]);
            } else {
                commandList->SetGraphicsRootDescriptorTable(textureSlots[index].index, textures[index]);
            }
        }
        return true;
    }

    bool ShaderMaterialSlot::Bind(ID3D12GraphicsCommandList* commandList, const ShaderMaterialPipeline& pipeline,
        UploadRing& uploadRing, D3D12_GPU_VIRTUAL_ADDRESS transform, D3D12_GPU_VIRTUAL_ADDRESS draw,
        D3D12_GPU_DESCRIPTOR_HANDLE mainTexture)
    {
        if (pipeline.GetTransformSlot().IsValid()) {
            commandList->SetGraphicsRootConstantBufferView(pipeline.GetTransformSlot().index, transform);
        }
        if (pipeline.GetDrawSlot().IsValid()) {
            commandList->SetGraphicsRootConstantBufferView(pipeline.GetDrawSlot().index, draw);
        }
        if (pipeline.GetTextureSlot().IsValid()) {
            commandList->SetGraphicsRootDescriptorTable(pipeline.GetTextureSlot().index, mainTexture);
        }
        return BindParams(commandList, pipeline.GetLayout(), pipeline.GetParamsSlot(),
            pipeline.GetExtraTextureSlots(), uploadRing);
    }

    bool ShaderMaterialSlot::BindSurface(ID3D12GraphicsCommandList* commandList, const SurfaceMaterialVariant& variant,
        UploadRing& uploadRing)
    {
        if (!variant.layout) {
            return true;
        }
        return BindParams(commandList, *variant.layout, variant.paramsSlot, variant.textureSlots, uploadRing);
    }

    bool ShaderMaterialSlot::BindParticle(ID3D12GraphicsCommandList* commandList, const ParticleMaterialPipeline& pipeline,
        UploadRing& uploadRing)
    {
        return BindParams(commandList, pipeline.GetLayout(), pipeline.GetParamsSlot(), pipeline.GetExtraTextureSlots(),
            uploadRing);
    }

    bool ShaderMaterialSlot::BindSurfaceDeform(ID3D12GraphicsCommandList* commandList, const SurfaceDeformVariant& variant,
        UploadRing& uploadRing)
    {
        if (!variant.layout) {
            return true;
        }
        return BindParams(commandList, *variant.layout, variant.paramsSlot, variant.textureSlots, uploadRing,
            /*compute=*/true);
    }
}
