#include "pch.h"
#include "Particle/Vfx/VisualEffects.h"

#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetInfo.h"
#include "Graphics/Asset/AssetRef.h"
#include "Particle/Vfx/VisualEffectComponent.h"
#include "Utility/Logger/Logger.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <vector>

namespace CoreEngine::VisualEffects
{
    namespace
    {
        /// @brief 使い回すオブジェクト 1 つ
        struct PoolEntry {
            ObjectId id;
            uint64_t serial = 0;  ///< 出した順の番号（小さいほど古い）
        };

        /// @brief オブジェクト管理 1 つ分の使い回しの一覧（エフェクトのパスごと）
        struct Pool {
            std::unordered_map<std::string, std::vector<PoolEntry>> entries;
            uint64_t nextSerial = 1;
        };

        std::map<const GameObjectManager*, Pool>& Pools()
        {
            static std::map<const GameObjectManager*, Pool> pools;
            return pools;
        }

        /// @brief 一覧からエフェクトの部品を引く（消えていれば nullptr）
        VisualEffectComponent* Resolve(const GameObjectManager& objects, const PoolEntry& entry)
        {
            GameObject* const object = objects.FindObject(entry.id);
            if (!object || object->IsMarkedForDestroy() || !object->IsHiddenInHierarchy()) {
                return nullptr;
            }
            return object->GetComponent<VisualEffectComponent>();
        }

        /// @brief 引くときの鍵（アセットとして引ければ GUID、引けなければパス）
        std::string MakeKey(const std::string& path)
        {
            if (const AssetInfo* const info = FindAssetInfo(path, AssetType::VisualEffect); info && !info->guid.empty()) {
                return info->guid;
            }
            return path;
        }

        /// @brief 新しいオブジェクトを作り、エフェクトを付ける
        VisualEffectComponent* CreateInstance(GameObjectManager& objects, const std::string& path)
        {
            auto owned = std::make_unique<GameObject>();
            owned->SetName("VFX " + std::filesystem::path(path).stem().string());
            owned->SetSerializeEnabled(false);
            owned->SetHiddenInHierarchy(true);
            GameObject* const object = objects.AddObject(std::move(owned));
            if (!object) {
                return nullptr;
            }
            object->GetOrAddComponent<TransformComponent>();
            VisualEffectComponent* const effect = object->AddComponent<VisualEffectComponent>();
            if (!effect) {
                object->Destroy();
                return nullptr;
            }
            effect->SetPlayOnAwake(false);
            effect->SetEffect(path);
            object->DispatchComponentStart();
            return effect;
        }

        /// @brief 新しいオブジェクトを作り、使い回しの一覧へ足す
        VisualEffectComponent* CreatePooled(GameObjectManager& objects, Pool& pool, std::vector<PoolEntry>& entries,
                                            const std::string& path)
        {
            VisualEffectComponent* const effect = CreateInstance(objects, path);
            if (effect) {
                entries.push_back(PoolEntry{ effect->GetOwner()->GetObjectId(), pool.nextSerial++ });
            }
            return effect;
        }

        /// @brief 使い回せるもの（無ければ作る・上限ならいちばん古いもの）を選ぶ
        VisualEffectComponent* Acquire(GameObjectManager& objects, const std::string& path)
        {
            if (path.empty()) {
                return nullptr;
            }
            Pool& pool = Pools()[&objects];
            std::vector<PoolEntry>& entries = pool.entries[MakeKey(path)];

            // 消えたオブジェクトを外す
            std::erase_if(entries, [&](const PoolEntry& entry) { return Resolve(objects, entry) == nullptr; });

            PoolEntry* chosen = nullptr;
            for (PoolEntry& entry : entries) {
                if (Resolve(objects, entry)->IsFinished()) {
                    chosen = &entry;
                    break;
                }
            }
            if (!chosen && entries.size() >= kMaxInstancesPerEffect) {
                chosen = &*std::min_element(entries.begin(), entries.end(),
                    [](const PoolEntry& a, const PoolEntry& b) { return a.serial < b.serial; });
            }

            VisualEffectComponent* effect = nullptr;
            if (chosen) {
                effect = Resolve(objects, *chosen);
                effect->Stop();
                effect->Clear();
                chosen->serial = pool.nextSerial++;
            } else {
                effect = CreatePooled(objects, pool, entries, path);
                if (!effect) {
                    return nullptr;
                }
            }

            if (effect->GetEmitterCount() == 0) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Graphics,
                    "エフェクト: 放出元がありません: {}", path);
            }
            return effect;
        }

        /// @brief 親・位置・向きを決めて先頭から再生する
        void Launch(VisualEffectComponent& effect, TransformComponent* parent,
                    const Vector3& position, const Vector3& rotation)
        {
            GameObject* const owner = effect.GetOwner();
            if (!owner) {
                return;
            }
            owner->SetActive(true);
            if (TransformComponent* const transform = owner->GetComponent<TransformComponent>()) {
                transform->SetParent(parent);
                transform->SetTranslate(position);
                transform->SetRotate(rotation);
                transform->SyncWorldMatrix();
            }
            effect.Restart();
        }
    }

    VisualEffectComponent* Play(GameObjectManager& objects, const std::string& path,
                                const Vector3& position, const Vector3& rotation)
    {
        VisualEffectComponent* const effect = Acquire(objects, path);
        if (effect) {
            Launch(*effect, nullptr, position, rotation);
        }
        return effect;
    }

    VisualEffectComponent* PlayAttached(GameObjectManager& objects, const std::string& path, GameObject& target)
    {
        VisualEffectComponent* const effect = Acquire(objects, path);
        if (effect) {
            Launch(*effect, target.GetComponent<TransformComponent>(),
                Vector3{ 0.0f, 0.0f, 0.0f }, Vector3{ 0.0f, 0.0f, 0.0f });
        }
        return effect;
    }

    void Prewarm(GameObjectManager& objects, const std::string& path, size_t count)
    {
        if (path.empty()) {
            return;
        }
        Pool& pool = Pools()[&objects];
        std::vector<PoolEntry>& entries = pool.entries[MakeKey(path)];
        std::erase_if(entries, [&](const PoolEntry& entry) { return Resolve(objects, entry) == nullptr; });

        const size_t wanted = (std::min)(count, kMaxInstancesPerEffect);
        while (entries.size() < wanted) {
            VisualEffectComponent* const effect = CreatePooled(objects, pool, entries, path);
            if (!effect) {
                return;
            }
            effect->PreloadSounds();
        }
    }

    void ClearAll(GameObjectManager& objects)
    {
        auto& pools = Pools();
        const auto it = pools.find(&objects);
        if (it == pools.end()) {
            return;
        }
        for (auto& [key, entries] : it->second.entries) {
            for (const PoolEntry& entry : entries) {
                if (VisualEffectComponent* const effect = Resolve(objects, entry)) {
                    effect->Stop();
                    effect->Clear();
                }
            }
        }
    }

    size_t GetPooledCount(const GameObjectManager& objects)
    {
        const auto& pools = Pools();
        const auto it = pools.find(&objects);
        if (it == pools.end()) {
            return 0;
        }
        size_t count = 0;
        for (const auto& [key, entries] : it->second.entries) {
            for (const PoolEntry& entry : entries) {
                if (Resolve(objects, entry)) {
                    ++count;
                }
            }
        }
        return count;
    }
}
