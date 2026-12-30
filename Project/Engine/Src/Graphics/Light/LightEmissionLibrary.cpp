#include "pch.h"
#include "LightEmissionLibrary.h"

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Texture/Derived/TextureDerivedData.h"
#include "Graphics/Texture/Gpu/TextureGpuUploader.h"
#include "Graphics/Texture/Load/TextureImageProcessor.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace CoreEngine
{
    namespace
    {
        constexpr size_t kMaxPictureSize = 512; ///< 光に使う絵の、長い辺の画素数の上限

        /// @brief 絵を読み、上限の大きさまで縮めてから、縮めた段を全部作る（圧縮しないリニアの色）
        HRESULT LoadPictureLevels(const std::string& path, DirectX::ScratchImage& out)
        {
            const std::filesystem::path source = ProjectPaths::Resolve(path);
            const DerivedData::Result derived = TextureDerivedData::Find(source, TextureColorSpace::SRGB);
            const std::filesystem::path& file = derived.path.empty() ? source : derived.path;
            DirectX::ScratchImage loaded;
            HRESULT hr = TextureImageProcessor::LoadTextureImage(file.wstring(), loaded, TextureColorSpace::SRGB);
            if (FAILED(hr)) {
                return hr;
            }
            const DirectX::Image* image = loaded.GetImage(0, 0, 0);
            DirectX::ScratchImage decompressed;
            if (image && DirectX::IsCompressed(image->format)) {
                hr = DirectX::Decompress(*image, DXGI_FORMAT_UNKNOWN, decompressed);
                if (FAILED(hr)) {
                    return hr;
                }
                image = decompressed.GetImage(0, 0, 0);
            }
            if (!image) {
                return E_FAIL;
            }
            DirectX::ScratchImage linear;
            hr = DirectX::Convert(*image, DXGI_FORMAT_R32G32B32A32_FLOAT, DirectX::TEX_FILTER_DEFAULT,
                DirectX::TEX_THRESHOLD_DEFAULT, linear);
            if (FAILED(hr)) {
                return hr;
            }

            // 縮めても平均の色が変わらないように、縦横を 2 の累乗へそろえてから面積の平均で縮める
            const DirectX::Image* full = linear.GetImage(0, 0, 0);
            const size_t width = std::bit_floor(full->width);
            const size_t height = std::bit_floor(full->height);
            DirectX::ScratchImage aligned;
            if (width != full->width || height != full->height) {
                hr = DirectX::Resize(*full, width, height,
                    DirectX::TEX_FILTER_TRIANGLE | DirectX::TEX_FILTER_FORCE_NON_WIC, aligned);
                if (FAILED(hr)) {
                    return hr;
                }
                full = aligned.GetImage(0, 0, 0);
            }
            DirectX::ScratchImage chain;
            if (width > 1 || height > 1) {
                hr = DirectX::GenerateMipMaps(*full, DirectX::TEX_FILTER_BOX | DirectX::TEX_FILTER_FORCE_NON_WIC, 0, chain);
            } else {
                hr = chain.InitializeFromImage(*full);
            }
            if (FAILED(hr)) {
                return hr;
            }

            // 上限より大きい段は使わない
            size_t first = 0;
            while (((std::max)(width, height) >> first) > kMaxPictureSize) {
                ++first;
            }
            const size_t levelCount = chain.GetMetadata().mipLevels - first;
            const DirectX::Image& top = *chain.GetImage(first, 0, 0);
            hr = out.Initialize2D(top.format, top.width, top.height, 1, levelCount);
            if (FAILED(hr)) {
                return hr;
            }
            for (size_t level = 0; level < levelCount; ++level) {
                const DirectX::Image& from = *chain.GetImage(first + level, 0, 0);
                std::memcpy(out.GetImage(level, 0, 0)->pixels, from.pixels, from.slicePitch);
            }
            return S_OK;
        }
    }

    void LightEmissionLibrary::Initialize(GraphicsCore& graphics)
    {
        graphics_ = &graphics;
        profileBuffer_.Create(graphics, sizeof(uint32_t), kMaxProfiles * LightProfile::kWords, "LightProfiles");
    }

    uint32_t LightEmissionLibrary::FindOrLoadProfile(const std::string& path)
    {
        if (path.empty()) {
            return 0;
        }
        if (const auto it = profileIds_.find(path); it != profileIds_.end()) {
            return it->second;
        }
        uint32_t id = 0;
        auto profile = std::make_unique<LightProfile>();
        std::string error;
        if (profiles_.size() >= kMaxProfiles) {
            Logger::GetInstance().Warnf(
                LogCategory::Graphics, "配光「{}」は使えません（同時に使える配光は {} 個まで）", path, kMaxProfiles);
        } else if (!LightProfile::LoadFile(ProjectPaths::Resolve(path), *profile, error)) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "配光「{}」を読めません: {}", path, error);
        } else {
            profiles_.push_back(std::move(profile));
            id = static_cast<uint32_t>(profiles_.size());
            profileIds_.emplace(path, id);
        }
        return id;
    }

    uint32_t LightEmissionLibrary::FindOrLoadPicture(const std::string& path)
    {
        if (path.empty()) {
            return 0;
        }
        if (const auto it = pictureIds_.find(path); it != pictureIds_.end()) {
            return it->second;
        }
        uint32_t id = 0;
        DirectX::ScratchImage levels;
        DirectX::ScratchImage packed;
        HRESULT hr = LoadPictureLevels(path, levels);
        if (SUCCEEDED(hr)) {
            hr = DirectX::Convert(levels.GetImages(), levels.GetImageCount(), levels.GetMetadata(), DXGI_FORMAT_R11G11B10_FLOAT,
                DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, packed);
        }
        if (FAILED(hr)) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "ライトに貼る絵「{}」を読めません（0x{:08X}）", path, static_cast<uint32_t>(hr));
            return 0;
        }
        TextureGpuUploader::UploadResult uploaded = TextureGpuUploader::UploadAndCreateSrv(graphics_, packed, path);
        const float* const average = reinterpret_cast<const float*>(
            levels.GetImage(levels.GetMetadata().mipLevels - 1, 0, 0)->pixels);
        Picture& picture = pictures_.emplace_back();
        picture.average = { average[0], average[1], average[2] };
        picture.resource = std::move(uploaded.texture);
        picture.descriptor = std::move(uploaded.descriptor);
        picture.texture = picture.descriptor.gpuHandle;
        id = static_cast<uint32_t>(pictures_.size());
        pictureIds_.emplace(path, id);
        return id;
    }

    void LightEmissionLibrary::Upload(ID3D12GraphicsCommandList* cmdList)
    {
        if (!graphics_ || !cmdList || !profileBuffer_.resource || uploadedProfiles_ >= profiles_.size()) {
            return;
        }
        constexpr uint32_t kProfileBytes = LightProfile::kWords * sizeof(uint32_t);
        const uint32_t count = static_cast<uint32_t>(profiles_.size() - uploadedProfiles_);
        const UploadAllocation upload = graphics_->GetUploadRing().Allocate(count * kProfileBytes);
        if (!upload.IsValid()) {
            return;
        }
        for (uint32_t i = 0; i < count; ++i) {
            std::memcpy(static_cast<uint8_t*>(upload.cpu) + static_cast<size_t>(i) * kProfileBytes,
                profiles_[uploadedProfiles_ + i]->samples.data(), kProfileBytes);
        }
        Barrier::Transition(cmdList, profileBuffer_.resource, D3D12_RESOURCE_STATE_COPY_DEST);
        cmdList->CopyBufferRegion(profileBuffer_.resource.Get(), uploadedProfiles_ * kProfileBytes,
            upload.resource, upload.resourceOffset, static_cast<UINT64>(count) * kProfileBytes);
        Barrier::Transition(cmdList, profileBuffer_.resource,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        uploadedProfiles_ = profiles_.size();
    }

    D3D12_GPU_DESCRIPTOR_HANDLE LightEmissionLibrary::GetProfilesSRVHandle() const
    {
        return profileBuffer_.resource ? profileBuffer_.srv.Gpu() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }
}
