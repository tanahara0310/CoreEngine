#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Graphics/Light/LightProfile.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief ライトが使う配光（.ies）と、発光面に貼る絵を読み、番号で引けるようにする
    /// @details 同じファイルは 1 つを使い回す。番号は 1 から始まり、0 は「使わない」。
    class LightEmissionLibrary
    {
    public:
        static constexpr uint32_t kMaxProfiles = 64; ///< 同時に使える配光の数

        /// @brief 発光面に貼る絵
        struct Picture {
            D3D12_GPU_DESCRIPTOR_HANDLE texture{};
            Vector3 average{ 1.0f, 1.0f, 1.0f }; ///< 絵全体の平均の色（リニア）
            Microsoft::WRL::ComPtr<ID3D12Resource> resource;
            DescriptorHandle descriptor;
        };

        void Initialize(GraphicsCore& graphics);

        /// @brief 配光の番号を引く（初めてなら読む）
        /// @param path プロジェクトの根からのパス（空なら 0）
        /// @return 読めない・数の上限に達しているときは 0（警告を出す）
        uint32_t FindOrLoadProfile(const std::string& path);

        /// @brief 絵の番号を引く（初めてなら、光に使う小さい絵を圧縮しないで作る）
        /// @return 読めなければ 0（警告を出す）
        uint32_t FindOrLoadPicture(const std::string& path);

        /// @brief 番号の配光（0 なら nullptr）
        const LightProfile* GetProfile(uint32_t id) const { return id != 0 && id <= profiles_.size() ? profiles_[id - 1].get() : nullptr; }

        /// @brief 番号の絵（0 なら nullptr）
        const Picture* GetPicture(uint32_t id) const { return id != 0 && id <= pictures_.size() ? &pictures_[id - 1] : nullptr; }

        /// @brief 新しく読んだ配光を GPU へ写す（シェーダが読む前に、フレームに 1 回呼ぶ）
        void Upload(ID3D12GraphicsCommandList* cmdList);

        /// @brief 配光の表（HLSL の gLightProfiles。番号 - 1 番目が 1 灯具）
        D3D12_GPU_DESCRIPTOR_HANDLE GetProfilesSRVHandle() const;

    private:
        GraphicsCore* graphics_ = nullptr;
        std::vector<std::unique_ptr<LightProfile>> profiles_;
        std::vector<Picture> pictures_;
        std::unordered_map<std::string, uint32_t> profileIds_; ///< パス → 番号（読めた物だけ）
        std::unordered_map<std::string, uint32_t> pictureIds_;
        GpuStructuredBuffer profileBuffer_;
        size_t uploadedProfiles_ = 0; ///< GPU へ写し終えた配光の数
    };
}
