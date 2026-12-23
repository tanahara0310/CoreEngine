#pragma once

#include "GameObject/Component/Environment/CVarToggleComponent.h"

namespace CoreEngine
{
/// @brief 物の映り込み（レイトレーシング反射）をシーンに置くコンポーネント
/// @details パラメータと有効・無効の実体は CVar（`r.RTReflection.*`）が持ち、保存はシーンの `_environment.json`。
///          チェックを切り替えると `r.RTReflection.Enabled` へ写り、CVar 側で切り替えると
///          `EnvironmentFeature` がチェックへ写す。
class RayTracedReflectionComponent final : public CVarToggleComponent {
public:
    const char* GetTypeName() const override { return "RayTracedReflection"; }
};
}
