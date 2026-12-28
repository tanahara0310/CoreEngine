#include "pch.h"
#include "Decals.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Decal/DecalCVars.h"
#include "Graphics/Decal/DecalComponent.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Graphics/Decal/DecalPlacement.h"
#include "Graphics/Decal/DecalRenderer.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Random/RandomGenerator.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <numbers>

namespace CoreEngine::Decals
{
    namespace
    {
        constexpr float kFadeSeconds = 0.3f; ///< 消える前に薄くする秒数
        constexpr float kForever = (std::numeric_limits<float>::infinity)();

        /// @brief 貼った 1 枚
        struct Spawned {
            int id = 0;
            DecalDraw draw;                        ///< 貼る値（何かに付いた物の行列は、相手から見た値）
            std::shared_ptr<const DecalLook> look; ///< draw が指す見た目の持ち主
            ObjectId target{};                     ///< 付いている相手（付いていなければ無効な ID）
            float remaining = kForever;            ///< 消えるまでの秒数

            bool IsFading() const { return remaining <= kFadeSeconds; }
        };

        /// @brief 貼った物を持つ部品（保存しない・一覧に出さないオブジェクトに付ける）
        class DecalPoolComponent final : public IComponent
        {
        public:
            std::vector<Spawned> decals; ///< 古い順

            const char* GetTypeName() const override { return "DecalPool"; }
            void OnEnable() override { Pools().push_back(this); }
            void OnDisable() override { std::erase(Pools(), this); }

            void LateUpdate() override
            {
                const float deltaTime = Time::DeltaTime();
                const GameObjectManager* const objects = GetOwner()->GetObjectManager();
                std::erase_if(decals, [&](Spawned& decal) {
                    decal.remaining -= deltaTime;
                    return decal.remaining <= 0.0f || (decal.target.IsValid() && !FindTarget(*objects, decal));
                });
            }

            /// @brief 付いている相手のトランスフォーム（消えていれば nullptr）
            static const TransformComponent* FindTarget(const GameObjectManager& objects, const Spawned& decal)
            {
                const GameObject* const object = objects.FindObject(decal.target);
                return object && !object->IsMarkedForDestroy() ? object->GetComponent<TransformComponent>() : nullptr;
            }

            /// @brief 貼ってある数が limit 以下になるまで、古い物から消し始める
            void FadeOldest(size_t limit)
            {
                size_t count = Count();
                for (auto it = decals.begin(); it != decals.end() && count > limit; ++it) {
                    if (!it->IsFading()) {
                        it->remaining = kFadeSeconds;
                        --count;
                    }
                }
            }

            size_t Count() const
            {
                return static_cast<size_t>(std::count_if(
                    decals.begin(), decals.end(), [](const Spawned& decal) { return !decal.IsFading(); }));
            }

            static DecalPoolComponent* Find(const GameObjectManager& objects)
            {
                const auto it = std::find_if(Pools().begin(), Pools().end(), [&](const DecalPoolComponent* pool) {
                    return pool->GetOwner()->GetObjectManager() == &objects;
                });
                return it != Pools().end() ? *it : nullptr;
            }

            static DecalPoolComponent* FindOrCreate(GameObjectManager& objects)
            {
                if (DecalPoolComponent* const pool = Find(objects)) {
                    return pool;
                }
                auto owned = std::make_unique<GameObject>();
                owned->SetName("Decals");
                owned->SetSerializeEnabled(false);
                owned->SetHiddenInHierarchy(true);
                GameObject* const object = objects.AddObject(std::move(owned));
                return object ? object->AddComponent<DecalPoolComponent>() : nullptr;
            }

            /// @brief 有効な部品の全部
            static std::vector<DecalPoolComponent*>& Pools()
            {
                static std::vector<DecalPoolComponent*> pools;
                return pools;
            }
        };

        int SpawnDecal(GameObjectManager& objects, const std::string& path, const Vector3& position,
            const Vector3& normal, const GameObject* target, float size, float seconds)
        {
            const size_t limit = static_cast<size_t>((std::max)(DecalCVars::MaxSpawned.Get(), 0));
            Spawned decal;
            decal.look = DecalLibrary::GetInstance().Get(path);
            const TransformComponent* const targetTransform =
                target ? target->GetComponent<TransformComponent>() : nullptr;
            if (limit == 0 || !decal.look || (target && !targetTransform)) {
                return 0;
            }
            DecalPoolComponent* const pool = DecalPoolComponent::FindOrCreate(objects);
            EngineSystem* const engine = pool ? pool->GetOwner()->GetEngineSystem() : nullptr;
            RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr;
            if (!domain || !domain->EnsureDecalInitialized()) {
                return 0;
            }

            RandomGenerator& random = RandomGenerator::GetInstance();
            const DecalDocument& document = decal.look->document;
            DecalDraw& draw = decal.draw;
            draw.look = decal.look.get();
            draw.world = MakeDecalMatrix(
                position, normal, { 1.0f, 0.0f, 0.0f }, random.GetFloat(0.0f, 2.0f * std::numbers::pi_v<float>));
            const float scale = size > 0.0f && document.placeSize.x > 0.0f ? size / document.placeSize.x : 1.0f;
            draw.size = ScaleDecalSize(document.placeSize, scale);
            draw.visibleDistance = GetDecalVisibleDistance(draw.size);
            draw.cell = random.GetInt(0, document.GetCellCount() - 1);
            draw.sequence = DecalComponent::IssueSequence();
            if (target) {
                decal.target = target->GetObjectId();
                draw.world = draw.world * MathCore::Matrix::Inverse(targetTransform->Get().GetWorldMatrix());
            }
            if (seconds > 0.0f) {
                decal.remaining = seconds;
            }
            static int lastId = 0;
            decal.id = ++lastId;
            pool->decals.push_back(std::move(decal));
            pool->FadeOldest(limit);
            return lastId;
        }
    }

    int Spawn(GameObjectManager& objects, const std::string& path, const Vector3& position, const Vector3& normal,
        float size, float seconds)
    {
        return SpawnDecal(objects, path, position, normal, nullptr, size, seconds);
    }

    int SpawnAttached(GameObjectManager& objects, const std::string& path, const Vector3& position,
        const Vector3& normal, const GameObject& target, float size, float seconds)
    {
        return SpawnDecal(objects, path, position, normal, &target, size, seconds);
    }

    bool Remove(const GameObjectManager& objects, int id)
    {
        if (DecalPoolComponent* const pool = DecalPoolComponent::Find(objects)) {
            for (Spawned& decal : pool->decals) {
                if (decal.id == id) {
                    decal.remaining = (std::min)(decal.remaining, kFadeSeconds);
                    return true;
                }
            }
        }
        return false;
    }

    void Clear(const GameObjectManager& objects)
    {
        if (DecalPoolComponent* const pool = DecalPoolComponent::Find(objects)) {
            pool->decals.clear();
        }
    }

    size_t GetCount(const GameObjectManager& objects)
    {
        const DecalPoolComponent* const pool = DecalPoolComponent::Find(objects);
        return pool ? pool->Count() : 0;
    }

    bool HasAny()
    {
        const auto& pools = DecalPoolComponent::Pools();
        return std::any_of(pools.begin(), pools.end(), [](const DecalPoolComponent* pool) { return !pool->decals.empty(); });
    }

    void AppendDraws(const GameObjectManager& objects, std::vector<DecalDraw>& draws)
    {
        const DecalPoolComponent* const pool = DecalPoolComponent::Find(objects);
        if (!pool) {
            return;
        }
        for (const Spawned& decal : pool->decals) {
            DecalDraw draw = decal.draw;
            draw.opacity *= (std::min)(decal.remaining / kFadeSeconds, 1.0f);
            if (decal.target.IsValid()) {
                const TransformComponent* const target = DecalPoolComponent::FindTarget(objects, decal);
                if (!target || !target->GetOwner()->IsActive()) {
                    continue;
                }
                draw.world = draw.world * target->Get().GetWorldMatrix();
            }
            draws.push_back(draw);
        }
    }
}
