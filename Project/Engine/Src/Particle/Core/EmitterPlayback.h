#pragma once

#include "Particle/Modules/EmissionModule.h"
#include "Particle/Modules/MainModule.h"

#include <cstdint>
#include <vector>

namespace CoreEngine
{
    /// @brief 粒を出す時間軸（再生の状態・周期の中の経過時間・バーストを出した回数・放出数の端数）
    /// @details 放出元が 1 つずつ持ち、1 フレームに出す数をこれで決める。
    ///          周期の長さはメインモジュールの長さ。ループなら越えた分を次の周期へ持ち越し、ループなしなら長さで終わる。
    ///          バーストは、周期の中の時刻（長さより後なら長さ）に達したフレームで出し、回数の分だけ間隔を空けて繰り返す。
    class EmitterPlayback
    {
    public:
        enum class State {
            Stopped,   ///< 止めている（Play で先頭から）
            Playing,   ///< 再生中
            Finished,  ///< ループなしで長さまで再生した
        };

        /// @brief 先頭から再生する（経過時間・バースト・放出数の端数を戻す）
        void Play();

        /// @brief 放出を止める（生きている粒はそのまま）
        void Stop() { state_ = State::Stopped; }

        /// @brief 時間を進め、このフレームに出す数を返す
        /// @param ratePerSecond このフレームの 1 秒に出す数
        /// @return 放出レートの分とバーストの分の合計（放出モジュールの有効・無効は見ない）
        uint32_t Advance(float deltaTime, const MainModule::MainData& main, const EmissionModule::EmissionData& emission,
                         float ratePerSecond);

        State GetState() const { return state_; }
        bool IsPlaying() const { return state_ == State::Playing; }

        /// @brief 今の周期の中の経過時間（秒）
        float GetElapsedTime() const { return elapsed_; }

        /// @brief 今の周期でまだ出していないバーストのうち、いちばん早い時刻
        /// @return 残っていなければ負の値
        float GetNextBurstTime(const MainModule::MainData& main, const EmissionModule::EmissionData& emission) const;

    private:
        /// @brief 今の周期で、時刻が limit 以下のまだ出していないバーストを出した数にする
        /// @return 出す粒の数
        uint32_t FireBurstsUpTo(float limit, float duration, const EmissionModule::EmissionData& emission);

        State state_ = State::Stopped;
        float elapsed_ = 0.0f;
        float emitRemainder_ = 0.0f;
        std::vector<uint32_t> burstFired_;  ///< 今の周期で各バーストを出した回数
    };
}
