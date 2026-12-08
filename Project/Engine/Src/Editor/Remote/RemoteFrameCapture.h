#pragma once

#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <cstdint>
#include <d3d12.h>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <wrl/client.h>

/// @file
/// @brief 命令の口の撮影（描き終えた絵を読み戻して PNG に書く）

namespace CoreEngine
{
    class GraphicsCore;
    class PostEffectManager;
}

namespace CoreEngine::Editor
{
    /// @brief 命令の口の撮影
    /// @details 頼まれたフレームの描画の終わりに読み戻し用のバッファへ写し、
    ///          GPU がそのフレームを終えた後のフレームで PNG に書く。窓が隠れていても撮れる。
    class RemoteFrameCapture
    {
    public:
        /// @brief 撮るもの
        enum class Target : uint8_t
        {
            Window,  ///< エディタの窓（UI まで描いたバックバッファ）
            Game,    ///< ゲームの画面（Game ビューに出している最終の絵）を基準の大きさで
        };

        /// @brief 撮った結果
        struct Result
        {
            bool success = false;
            std::string message;  ///< 撮れなかった理由
            std::filesystem::path file;
            uint32_t width = 0;
            uint32_t height = 0;
        };

        RemoteFrameCapture() = default;
        ~RemoteFrameCapture() = default;
        RemoteFrameCapture(const RemoteFrameCapture&) = delete;
        RemoteFrameCapture& operator=(const RemoteFrameCapture&) = delete;

        void Initialize(GraphicsCore* graphics, PostEffectManager* postEffects);

        /// @brief 頼みを取り消し、描き先を手放す（GPU の完了を待たずに呼べる）
        void Finalize();

        /// @brief 撮る頼みを積む（このフレームの描画の終わりに写す）
        /// @return 頼みの番号
        uint64_t Request(Target target, std::filesystem::path file);

        /// @brief 終わった頼みの結果を受け取る（まだなら nullopt）
        std::optional<Result> TakeResult(uint64_t id);

        /// @brief 頼みを取り消す
        void Cancel(uint64_t id);

        /// @brief 頼みを全部取り消す
        void CancelAll();

        /// @brief 描画を全部記録した後（バックバッファを提示へ戻す前）に呼び、頼まれた写しを積む
        void Record(ID3D12GraphicsCommandList* cmdList);

        /// @brief 提示の後に呼び、写しを積んだフレームのフェンス値を控える
        void AfterPresent();

        /// @brief GPU が写し終えた頼みを PNG に書く
        void Complete();

    private:
        enum class Stage : uint8_t
        {
            Requested,
            Recorded,
            Submitted,
            Finished,
        };

        struct Job
        {
            uint64_t id = 0;
            Target target = Target::Game;
            std::filesystem::path file;
            Stage stage = Stage::Requested;
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            uint64_t fence = 0;
            Result result;
        };

        /// @brief 撮るものを読み戻し用のバッファへ写す命令を積む（できなければ理由を結果に入れて終える）
        void RecordJob(ID3D12GraphicsCommandList* cmdList, Job& job);
        bool RecordWindow(ID3D12GraphicsCommandList* cmdList, Job& job);
        bool RecordGame(ID3D12GraphicsCommandList* cmdList, Job& job);

        /// @brief 読み戻し用のバッファを作り、source の中身を写す命令を積む
        bool CopyToReadback(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* source, Job& job);

        /// @brief ゲームの画面を描き直す先を、まだ無ければ作る
        bool EnsureGameTarget();

        void WritePng(Job& job);

        /// @brief 読み戻し用のバッファを GPU が使い終えた後に手放す
        void ReleaseReadback(Job& job);

        GraphicsCore* graphics_ = nullptr;
        PostEffectManager* postEffects_ = nullptr;
        GpuResource gameTarget_;
        UniqueDescriptor gameRtv_;
        bool gameTargetFailed_ = false;
        std::vector<Job> jobs_;
        uint64_t nextId_ = 1;
    };
}
