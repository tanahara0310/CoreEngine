#pragma once

#include "ISceneFeature.h"
#include "Graphics/Light/Light.h"

namespace CoreEngine
{
    class GameObject;

    /// @brief シーンのライトを束ねる Feature
    /// @details ライト 1 灯は `LightComponent` が持つ。この Feature は
    ///          ①シーンが自前のライトを持たないときのための既定の太陽を 1 灯置き、
    ///          ②毎フレーム全灯ぶんの値を `LightManager` の実体へ写す。
    ///          GPU への転送は、描画の頭で EngineSystem が行う。
    class LightingFeature : public ISceneFeature {
    public:
        /// @brief 既定の太陽のオブジェクト名
        static constexpr const char* kDefaultSunObjectName = "Sun";

        const char* GetName() const override { return "Lighting"; }

        /// @brief 既定の太陽のオブジェクトを置く
        /// @note 保存データの復元より前に置く。復元で同じ名前のライトが来たら、
        ///       PostSceneInitialize でこちらを引っ込める。
        void Initialize(SceneContext& ctx) override;

        /// @brief シーンが自前の平行光源（月を除く）を持っていたら、既定の太陽を引っ込める
        void PostSceneInitialize(SceneContext& ctx) override;

        /// @brief 全ライトの値を実体へ写す（FrameStart）
        void Update(SceneContext& ctx, SceneUpdatePhase phase) override;

        /// @brief 停止中も回す（止めるとライトのパラメータ編集が画面に出ない）
        bool RunsWhileStopped() const override { return true; }

    private:
        /// @brief 既定の太陽のオブジェクトを作る
        void CreateDefaultSun(SceneContext& ctx);

        /// 既定の太陽のオブジェクト（シーンが自前のライトを持っていたら引っ込めて nullptr）
        GameObject* defaultSun_ = nullptr;
    };
}
