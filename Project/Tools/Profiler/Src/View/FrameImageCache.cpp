#include "View/FrameImageCache.h"

#include "Capture/TracyAccess.h"

#include <d3d11.h>
#include <zstd.h>

#include <algorithm>

namespace CoreEngine::Profiler
{
    namespace
    {
        ID3D11Device* g_device = nullptr;

        /// @brief 持っておく画像の数
        constexpr size_t kMaxTextures = 160;

        /// @brief 1 回の Update で作る画像の数
        constexpr size_t kMaxCreatesPerUpdate = 24;

        /// @brief フレームと写真の対応を毎回見直す、最後のフレームの数
        constexpr size_t kRecheckFrames = 8;
    }

    FrameImageCache::FrameImageCache()
        : context_(ZSTD_createDCtx())
    {
    }

    FrameImageCache::~FrameImageCache()
    {
        Reset();
        ZSTD_freeDCtx(context_);
    }

    void FrameImageCache::SetDevice(ID3D11Device* device)
    {
        g_device = device;
    }

    void FrameImageCache::Release(Entry& entry)
    {
        if (entry.view) {
            entry.view->Release();
            entry.view = nullptr;
        }
    }

    void FrameImageCache::Reset()
    {
        for (auto& [index, entry] : textures_) {
            Release(entry);
        }
        textures_.clear();
        imageOf_.clear();
        imageFrames_ = 0;
        requests_.clear();
        failed_.clear();
    }

    void FrameImageCache::Evict()
    {
        while (textures_.size() > kMaxTextures) {
            auto oldest = textures_.begin();
            for (auto it = textures_.begin(); it != textures_.end(); ++it) {
                if (it->second.lastUse < oldest->second.lastUse) {
                    oldest = it;
                }
            }
            Release(oldest->second);
            textures_.erase(oldest);
        }
    }

    void FrameImageCache::Update(const tracy::Worker& worker)
    {
        const tracy::FrameData* base = worker.GetFramesBase();
        const size_t count = base ? base->frames.size() : 0;
        if (count < imageOf_.size()) {
            Reset();
        }
        const size_t from = imageOf_.size() > kRecheckFrames ? imageOf_.size() - kRecheckFrames : 0;
        imageOf_.resize(count, -1);
        for (size_t i = from; i < count; ++i) {
            const int32_t image = base->frames[i].frameImage;
            if (imageOf_[i] < 0 && image >= 0) {
                ++imageFrames_;
            }
            imageOf_[i] = image;
        }

        if (requests_.empty() || !g_device) {
            requests_.clear();
            return;
        }
        const auto& images = worker.GetFrameImages();
        size_t created = 0;
        for (const int32_t index : requests_) {
            if (created >= kMaxCreatesPerUpdate) {
                break;
            }
            if (index < 0 || static_cast<size_t>(index) >= images.size() || textures_.contains(index)) {
                continue;
            }
            const tracy::FrameImage& image = *images[static_cast<size_t>(index)];
            const size_t bytes = static_cast<size_t>(image.w) * image.h / 2;
            if (image.w == 0 || image.h == 0 || image.w % 4 != 0 || image.h % 4 != 0) {
                failed_.push_back(index);
                continue;
            }
            buffer_.resize(bytes);
            const size_t written = ZSTD_decompressDCtx(context_, buffer_.data(), bytes, image.ptr, image.csz);
            if (ZSTD_isError(written) || written != bytes) {
                failed_.push_back(index);
                continue;
            }
            if (image.flip) {
                // DXT1 のブロックの行を上下に入れ替え、ブロックの中の 4 行も入れ替える
                const size_t blockRow = static_cast<size_t>(image.w / 4) * 8;
                const size_t rows = image.h / 4;
                std::vector<char> flipped(bytes);
                for (size_t r = 0; r < rows; ++r) {
                    const char* src = buffer_.data() + (rows - 1 - r) * blockRow;
                    char* dst = flipped.data() + r * blockRow;
                    for (size_t b = 0; b < blockRow; b += 8) {
                        std::copy(src + b, src + b + 4, dst + b);
                        dst[b + 4] = src[b + 7];
                        dst[b + 5] = src[b + 6];
                        dst[b + 6] = src[b + 5];
                        dst[b + 7] = src[b + 4];
                    }
                }
                buffer_.swap(flipped);
            }

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = image.w;
            desc.Height = image.h;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_BC1_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{};
            data.pSysMem = buffer_.data();
            data.SysMemPitch = static_cast<UINT>(image.w / 4) * 8;
            ID3D11Texture2D* texture = nullptr;
            if (FAILED(g_device->CreateTexture2D(&desc, &data, &texture)) || !texture) {
                failed_.push_back(index);
                continue;
            }
            ID3D11ShaderResourceView* view = nullptr;
            const HRESULT hr = g_device->CreateShaderResourceView(texture, nullptr, &view);
            texture->Release();
            if (FAILED(hr) || !view) {
                failed_.push_back(index);
                continue;
            }
            textures_[index] = Entry{ view, ++useCounter_ };
            ++created;
        }
        requests_.clear();
        Evict();
    }

    ImTextureID FrameImageCache::Get(size_t frame)
    {
        if (!HasImage(frame)) {
            return ImTextureID{};
        }
        const int32_t index = imageOf_[frame];
        if (const auto it = textures_.find(index); it != textures_.end()) {
            it->second.lastUse = ++useCounter_;
            return reinterpret_cast<ImTextureID>(it->second.view);
        }
        if (std::find(failed_.begin(), failed_.end(), index) == failed_.end()
            && std::find(requests_.begin(), requests_.end(), index) == requests_.end()) {
            requests_.push_back(index);
        }
        return ImTextureID{};
    }

    bool FrameImageCache::Image(size_t frame, float width)
    {
        if (!HasImage(frame)) {
            return false;
        }
        const ImVec2 size(width, width * kHeight / kWidth);
        const ImTextureID texture = Get(frame);
        if (!texture) {
            ImGui::Dummy(size);
            return true;
        }
        ImGui::Image(texture, size);
        return true;
    }
}
