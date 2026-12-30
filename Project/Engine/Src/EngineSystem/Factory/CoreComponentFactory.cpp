#include "pch.h"
#include "CoreComponentFactory.h"
#include "../EngineSystem.h"
#include "WinApp/WinApp.h"

#include "Utility/FrameRate/FrameRateController.h"
#include "Input/InputManager.h"
#include "Audio/AudioSystem.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Render/Model/BaseModelRenderer.h"
#include "Graphics/Render/Particle/ModelParticleRenderer.h"

namespace CoreEngine
{
    void CoreComponentFactory::SetupFrameRate(EngineSystem& engine)
    {
        engine.CreateAndRegisterComponent<FrameRateController>(EngineSystem::FactoryKey{}); // 60FPS固定
    }

    void CoreComponentFactory::SetupInput(EngineSystem& engine)
    {
        engine.CreateAndRegisterComponent<InputManager>(EngineSystem::FactoryKey{},
            engine.GetWinApp()->GetInstance(), engine.GetWinApp()->GetHwnd());
    }

    void CoreComponentFactory::SetupAudio(EngineSystem& engine)
    {
        auto audioSystem = std::make_unique<AudioSystem>();

        // 初期化（XAudio2 デバイス開通 + MFStartup）は実測 0.676 秒すべてが待ちで、
        // CPU を 1 ミリ秒も使わない。起動シーケンス上で待つ理由が無いので裏で流す。
        // 実際に音を使う入口（LoadClip / Play / Shutdown）が内部で合流するので、
        // 呼び出し側が完了を管理する必要は無い
        // （SetMasterVolume は待たずに値だけ覚えて初期化完了時に反映する）
        audioSystem->BeginInitializeAsync();

        engine.RegisterComponent(EngineSystem::FactoryKey{}, std::move(audioSystem));
    }

    void CoreComponentFactory::SetupLight(EngineSystem& engine)
    {
        auto* dxCommon = engine.GetService<GraphicsCore>();

        // デフォルトライトは作成しない（各シーンで個別に作成する）
        LightManager* lightManagerPtr =
            engine.CreateAndRegisterComponent<LightManager>(
                EngineSystem::FactoryKey{}, *dxCommon, engine.GetService<ShaderProgramCache>());

        // Model / SkinnedModel の両レンダラーに LightManager を一括設定
        if (auto* renderManager = engine.GetService<RenderManager>()) {
            for (auto passType : { RenderPassType::Model, RenderPassType::SkinnedModel }) {
                if (auto* r = renderManager->GetRendererAs<BaseModelRenderer>(passType)) {
                    r->SetLightManager(lightManagerPtr);
                }
            }

            // モデルの粒はいつも、板ポリの粒は「光を受ける」放出元だけ照らす
            for (auto passType : { RenderPassType::Particle, RenderPassType::ModelParticle, RenderPassType::GpuParticle }) {
                if (auto* r = renderManager->GetRendererAs<BaseParticleRenderer>(passType)) {
                    r->SetLightManager(lightManagerPtr);
                }
            }
        }
    }
}
