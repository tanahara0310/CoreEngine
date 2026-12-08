#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

/// @file
/// @brief 命令の口からゲームの入力を差し込む

namespace CoreEngine
{
    class InputQuery;
}

namespace CoreEngine::Editor
{
    /// @brief 命令の口が押したことにしている入力（アクションとキー）を持ち、決めた長さで離す
    /// @details 押した・離したは、次のフレームの入力の取り込みからゲームに見える。
    ///          長さは命令の口のフレームの番号（`Advance` のたびに 1 進む）で数える。
    class RemoteInput
    {
    public:
        /// @brief 押したことにする相手
        struct Target
        {
            enum class Kind : uint8_t
            {
                Action,
                Key,
            };
            Kind kind = Kind::Action;
            uint32_t code = 0;  ///< アクションの添字か、キーの番号（DIK）

            friend bool operator==(const Target&, const Target&) = default;
        };

        void Initialize(InputQuery* query);

        /// @brief 押したことにする（押している相手なら、値と長さを決め直す）
        /// @param value アクションのアナログの値（0 より大きく 1 以下）。キーでは押しているかだけを見る
        /// @param frames 押している長さ。0 なら離すまで押したまま
        /// @return 離したのがゲームに見え、そのフレームの更新まで済む番号（frames が 0 なら 0）
        uint64_t Press(const Target& target, float value, uint32_t frames);

        /// @brief 離したことにする
        void Release(const Target& target);

        /// @brief 全部離す
        /// @return 押したことにしていた数
        size_t ReleaseAll();

        /// @brief 命令を実行する前に毎フレーム呼び、押す長さが尽きたものを離す
        void Advance();

        /// @brief 命令の口のフレームの番号
        uint64_t Frame() const noexcept { return frame_; }

    private:
        struct Held
        {
            Target target;
            uint64_t releaseFrame = 0;  ///< この番号の Advance で離す（0 なら離すまで押したまま）
        };

        void Apply(const Target& target, float value);

        InputQuery* query_ = nullptr;
        std::vector<Held> held_;
        uint64_t frame_ = 0;
    };
}
