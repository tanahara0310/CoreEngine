#pragma once

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

struct ID3D11Device;
struct ID3D11ShaderResourceView;
struct ZSTD_DCtx_s;

namespace tracy
{
    class Worker;
}

/// @file FrameImageCache.h
/// @brief 記録のフレームの画面写真を、画面に出す画像にして持つ

namespace CoreEngine::Profiler
{
    class FrameImageCache
    {
    public:
        /// @brief 写真の大きさ（エンジンが撮る大きさ）
        static constexpr float kWidth = 320.0f;
        static constexpr float kHeight = 180.0f;

        FrameImageCache();
        ~FrameImageCache();
        FrameImageCache(const FrameImageCache&) = delete;
        FrameImageCache& operator=(const FrameImageCache&) = delete;

        /// @brief 画像を作る D3D11 の装置（窓を作った後に 1 回）
        static void SetDevice(ID3D11Device* device);

        /// @brief 持っている画像を捨てる（記録を差し替えたとき）
        void Reset();

        /// @brief 鍵をかけた受け取り役から、フレームと写真の対応を写し、頼まれたフレームの写真を画像にする
        void Update(const tracy::Worker& worker);

        /// @brief 写真の付いたフレームがあるか
        bool HasImages() const { return imageFrames_ > 0; }

        /// @brief frame に写真が付いているか
        bool HasImage(size_t frame) const { return frame < imageOf_.size() && imageOf_[frame] >= 0; }

        /// @brief frame の写真の画像。まだ画像にしていなければ頼んで 0 を返す（次の Update で作る）
        ImTextureID Get(size_t frame);

        /// @brief frame の写真を、横 width で描く（写真が無ければ何もせず false）
        bool Image(size_t frame, float width);

    private:
        struct Entry
        {
            ID3D11ShaderResourceView* view = nullptr;
            uint64_t lastUse = 0;
        };

        void Release(Entry& entry);
        void Evict();

        std::vector<int32_t> imageOf_; ///< フレームごとの写真の番号（無ければ -1）
        size_t imageFrames_ = 0;
        std::unordered_map<int32_t, Entry> textures_;
        std::vector<int32_t> requests_;
        std::vector<int32_t> failed_;
        std::vector<char> buffer_;
        ZSTD_DCtx_s* context_ = nullptr;
        uint64_t useCounter_ = 0;
    };
}
