#include "pch.h"
#include "Script/ScriptCVarWrites.h"

#ifdef CORE_EDITOR

#include "EngineSystem/PlaybackState.h"
#include "Utility/CVar/CVar.h"
#include "Utility/CVar/CVarTemporaryValues.h"

#include <unordered_map>
#include <utility>

namespace CoreEngine::Script::CVarWrites
{
    namespace
    {
        std::unordered_map<ICVar*, CVarValue>& Originals()
        {
            static std::unordered_map<ICVar*, CVarValue> originals;
            return originals;
        }
    }

    void RememberOriginal(ICVar& cvar)
    {
        if (!PlaybackStateManager::GetInstance().IsInPlayMode() || Originals().contains(&cvar)) {
            return;
        }
        // 一時的に変えてある CVar は、保存に使う元の値を控える
        const CVarValue* const saved = CVarTemporaryValues::FindSaved(cvar);
        Originals().emplace(&cvar, saved ? *saved : CVarTemporaryValues::Read(cvar));
    }

    void RestoreAll()
    {
        for (const auto& [cvar, original] : std::exchange(Originals(), {})) {
            CVarTemporaryValues::Write(*cvar, original);
        }
    }
}

#else

namespace CoreEngine::Script::CVarWrites
{
    void RememberOriginal(ICVar&) {}
    void RestoreAll() {}
}

#endif // CORE_EDITOR
