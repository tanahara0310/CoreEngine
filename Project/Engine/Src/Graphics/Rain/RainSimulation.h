#pragma once

namespace CoreEngine
{
    /// @brief 雨の強さと、地面の濡れ具合
    struct RainWeather {
        float amount = 0.0f;  ///< 雨の強さ（0 = 降っていない・1 = 土砂降り）
        float wetness = 0.0f; ///< 面の濡れ（0 = 乾いている・1 = 濡れきっている）
        float puddles = 0.0f; ///< 水たまりのたまり具合（0 = 無い・1 = 決めた量までたまっている）
        float time = 0.0f;    ///< 降り始めてからの時間 [秒]（波紋や雨粒を動かす）
    };

    /// @brief 降ると濡れ、止むと乾く、時間の進み方
    /// @details 濡れは早く増えて早く乾き、水たまりはゆっくり増えてゆっくり減る。
    ///          雨の強さは、スクリプトが SetAmount を呼ぶまで `r.Rain.Amount` に従う。
    class RainSimulation
    {
    public:
        const RainWeather& GetWeather() const { return weather_; }

        /// @brief 始めの姿（`r.Rain.Amount`・`InitialWetness`・`InitialPuddles`）へ戻す
        void Reset();

        /// @brief 時間を進める
        void Step(float deltaTime);

        /// @brief 雨の強さを、seconds 秒かけて amount にする（0 秒ならすぐ）
        void SetAmount(float amount, float seconds);

        /// @brief 濡れと水たまりを、すぐこの値にする
        void SetWetness(float wetness, float puddles);

    private:
        RainWeather weather_;
        float targetAmount_ = 0.0f;
        float amountPerSecond_ = 0.0f; ///< 目標へ向かう速さ
        bool isAmountScripted_ = false; ///< スクリプトが強さを決めているか
    };
}
