#pragma once

#include "Graphics/Decal/DecalDocument.h"

#include <cstdint>
#include <d3d12.h>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace CoreEngine
{
    /// @brief 読み込んだデカールの見た目（ファイルの中身と、画像の SRV）
    struct DecalLook {
        DecalDocument document;
        D3D12_GPU_DESCRIPTOR_HANDLE colorTexture{};   ///< 画像が無ければ 0
        D3D12_GPU_DESCRIPTOR_HANDLE opacityTexture{};
        D3D12_GPU_DESCRIPTOR_HANDLE normalTexture{};
        D3D12_GPU_DESCRIPTOR_HANDLE surfaceTexture{};
        D3D12_GPU_DESCRIPTOR_HANDLE emissiveTexture{};
        float halfTexel = 0.0f; ///< いちばん粗い画像の、画素の半分の幅（画像の UV）
    };

    /// @brief 読み込んだデカール（.decal）を、パスごとに 1 つずつ共有する
    /// @details エディタではファイルの更新を見て読み直す。中身が変わると、使っている部品の全部へすぐ効く。
    class DecalLibrary
    {
    public:
        static DecalLibrary& GetInstance();

        /// @brief デカールを引く（初めてなら読む）
        /// @param pathOrName `Application/Assets/…` のパスかファイル名
        /// @return 見つからない・読めなければ nullptr
        std::shared_ptr<const DecalLook> Get(std::string_view pathOrName);

        /// @brief 読み込んだ中身を差し替える（まだ読んでいないファイルなら何もしない）
        /// @param fullPath .decal のフルパス
        void Update(const std::filesystem::path& fullPath, const DecalDocument& document);

        /// @brief 読んだファイルが書き換わっていれば読み直す（ときどきだけ見る）
        void CheckFileChanges();

        /// @brief 読み込んだデカールを全部捨てる
        void Clear() { entries_.clear(); }

    private:
        struct Entry {
            std::shared_ptr<DecalLook> look;
            std::filesystem::path fullPath;
            std::filesystem::file_time_type writeTime{};
        };

        DecalLibrary() = default;

        std::unordered_map<std::string, Entry> entries_; ///< プロジェクトの根からのパス → 中身
        uint32_t framesUntilCheck_ = 0;
    };
}
