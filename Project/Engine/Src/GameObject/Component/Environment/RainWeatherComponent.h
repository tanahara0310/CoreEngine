#pragma once

#include "GameObject/Component/Environment/CVarToggleComponent.h"

namespace CoreEngine
{
/// @brief 雨をシーンに置くコンポーネント
/// @details パラメータと有効・無効の実体は CVar（`r.Rain.*`）が持ち、保存はシーンの `_environment.json`。
///          チェックを切り替えると `r.Rain.Enabled` へ写り、CVar 側で切り替えると
///          `EnvironmentFeature` がチェックへ写す。
class RainWeatherComponent final : public CVarToggleComponent {
public:
    const char* GetTypeName() const override { return "RainWeather"; }
};
}
