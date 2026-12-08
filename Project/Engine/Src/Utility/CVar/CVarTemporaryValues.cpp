#include "pch.h"
#include "CVarTemporaryValues.h"
#include "CVar.h"

#include <algorithm>
#include <type_traits>
#include <vector>

namespace CoreEngine::CVarTemporaryValues
{
    namespace
    {
        /// @brief 預かっている 1 件
        struct Entry
        {
            ICVar* cvar = nullptr;
            CVarValue saved;        ///< 元の値
            uint32_t revision = 0;  ///< 書いた直後の通番
        };

        std::vector<Entry>& Entries()
        {
            static std::vector<Entry> entries;
            return entries;
        }

        std::vector<Entry>::iterator FindEntry(const ICVar& cvar)
        {
            auto& entries = Entries();
            return std::find_if(entries.begin(), entries.end(),
                [&](const Entry& entry) { return entry.cvar == &cvar; });
        }

        /// @brief 書いた後に別の経路で値が変わったか
        bool IsOverwritten(const Entry& entry)
        {
            return entry.cvar->GetRevision() != entry.revision;
        }
    }

    CVarValue Read(const ICVar& cvar)
    {
        return VisitCVarType(cvar.GetType(), [&](auto* tag) -> CVarValue {
            using T = std::remove_pointer_t<decltype(tag)>;
            return cvar.As<T>()->Get();
        });
    }

    bool Write(ICVar& cvar, const CVarValue& value)
    {
        return VisitCVarType(cvar.GetType(), [&](auto* tag) {
            using T = std::remove_pointer_t<decltype(tag)>;
            const T* const typed = std::get_if<T>(&value);
            if (!typed) {
                return false;
            }
            cvar.As<T>()->Set(*typed);
            return true;
        });
    }

    bool Assign(ICVar& cvar, const CVarValue& value)
    {
        auto it = FindEntry(cvar);
        if (it != Entries().end() && IsOverwritten(*it)) {
            Entries().erase(it);
            it = Entries().end();
        }
        const CVarValue original = Read(cvar);
        if (!Write(cvar, value)) {
            return false;
        }
        if (it == Entries().end()) {
            Entries().push_back({ &cvar, original, cvar.GetRevision() });
        } else {
            it->revision = cvar.GetRevision();
        }
        return true;
    }

    const CVarValue* FindSaved(const ICVar& cvar)
    {
        const auto it = FindEntry(cvar);
        if (it == Entries().end()) {
            return nullptr;
        }
        if (IsOverwritten(*it)) {
            Entries().erase(it);
            return nullptr;
        }
        return &it->saved;
    }

    bool IsTemporary(const ICVar& cvar)
    {
        return FindSaved(cvar) != nullptr;
    }

    bool Restore(ICVar& cvar)
    {
        const auto it = FindEntry(cvar);
        if (it == Entries().end()) {
            return false;
        }
        const Entry entry = *it;
        Entries().erase(it);
        if (IsOverwritten(entry)) {
            return false;
        }
        Write(cvar, entry.saved);
        return true;
    }

    std::size_t RestoreAll()
    {
        std::vector<Entry> entries;
        entries.swap(Entries());
        std::size_t restored = 0;
        for (const Entry& entry : entries) {
            if (IsOverwritten(entry)) {
                continue;
            }
            Write(*entry.cvar, entry.saved);
            ++restored;
        }
        return restored;
    }
}
