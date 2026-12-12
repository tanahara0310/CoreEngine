#pragma once

#include "GameObject/Component/Environment/CVarToggleComponent.h"

namespace CoreEngine
{
/// @brief 動く光の照り返し（DDGI）をシーンに置くコンポーネント
/// @details パラメータと有効・無効の実体は CVar（`r.DDGI.*`）が持ち、保存はシーンの `_environment.json`。
///          このコンポーネントは「シーンで照り返しを使う」ことを表す置き場所。
///          チェックを切り替えると `r.DDGI.Enabled` へ写り、CVar 側で切り替えると
///          `EnvironmentFeature` がチェックへ写す。
class DynamicDiffuseGIComponent final : public CVarToggleComponent {
public:
    const char* GetTypeName() const override { return "DynamicDiffuseGI"; }
};
}
