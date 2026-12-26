#include "pch.h"
#include "AnimatorComponent.h"

#include "Animation/BlendTree.h"
#include "EngineSystem/EngineSystem.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/GameObject.h"
#include "Graphics/Line/LineManager.h"
#include "Graphics/Model/Animation/Animation.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Model/Skeleton/BindPoseMesh.h"
#include "Math/MathCore.h"
#include "GameObject/Component/Render/SpriteAnimatorComponent.h"
#include "GameObject/Component/Render/SpriteRendererComponent.h"
#include "Physics/CharacterControllerComponent.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Profiler/ProfileZone.h"

#include <algorithm>
#include <string_view>

REFLECT_DEFINE_BEGIN(CoreEngine::AnimatorComponent, "アニメーション")
    REFLECT_PARTIAL()
    REFLECT_JSON(SaveClipsToJson, LoadClipsFromJson)
    REFLECT_ACCESSOR("model", "モデル", GetModelPath, SetModelPath,
        p.tooltip = "骨入りのモデル（空なら同じオブジェクトのメッシュ描画のモデルを使う）")
    REFLECT_ASSET_REF(controller_, "設定")
    REFLECT_PROPERTY(speed_, "速さ", p.range = Range(0.0f, 4.0f, 0.01f), p.tooltip = "全体の速さの倍率。1 で各状態の速さどおり")
    REFLECT_PROPERTY(applyRootMotion_, "クリップの移動で動かす",
        p.tooltip = "最初のレイヤーのクリップの根の骨の水平の移動と向きの回転でオブジェクトを動かす（キャラクターコントローラーがあればその移動で動かす）")
    REFLECT_READONLY_ACCESSOR("currentState", "今の状態", GetCurrentState)
    REFLECT_READONLY_ACCESSOR("normalizedTime", "進み", GetNormalizedTime)
    REFLECT_READONLY_ACCESSOR("isInTransition", "遷移の途中", IsInTransition)
    REFLECT_METHOD("SetFloat", "数のパラメータを書く", SetFloat)
    REFLECT_METHOD("GetFloat", "数のパラメータを読む", GetFloat)
    REFLECT_METHOD("SetInt", "整数のパラメータを書く", SetInt)
    REFLECT_METHOD("GetInt", "整数のパラメータを読む", GetInt)
    REFLECT_METHOD("SetBool", "真偽のパラメータを書く", SetBool)
    REFLECT_METHOD("GetBool", "真偽のパラメータを読む", GetBool)
    REFLECT_METHOD("SetTrigger", "トリガーを立てる", SetTrigger)
    REFLECT_METHOD("ResetTrigger", "トリガーを下ろす", ResetTrigger)
    REFLECT_METHOD("Play", "状態をすぐ切り替える", Play)
    REFLECT_METHOD("CrossFade", "混ぜながら状態を切り替える", CrossFade)
    REFLECT_METHOD("IsInState", "今の状態か", IsInState)
    REFLECT_METHOD("SetLayerWeight", "レイヤーの重みを変える", SetLayerWeight)
    REFLECT_METHOD("GetLayerWeight", "レイヤーの重みを読む", GetLayerWeight)
    REFLECT_METHOD("GetLayerState", "レイヤーの今の状態", GetLayerState)
    REFLECT_METHOD("IsInLayerState", "レイヤーの今の状態か", IsInLayerState)
    REFLECT_METHOD("PlayInLayer", "レイヤーの状態をすぐ切り替える", PlayInLayer)
    REFLECT_METHOD("CrossFadeInLayer", "レイヤーの状態を混ぜながら切り替える", CrossFadeInLayer)
    REFLECT_METHOD("GetLayerNormalizedTime", "レイヤーの今の状態の進み", GetLayerNormalizedTime)
    REFLECT_METHOD("Switch", "クリップの切り替え", Switch)
    REFLECT_METHOD("SwitchWithBlend", "クリップの切り替え（ブレンド）", SwitchWithBlend)
    REFLECT_METHOD("GetCurrentClipName", "再生中のクリップ名", GetCurrentClipName)
REFLECT_DEFINE_END()
REFLECT_REGISTER(CoreEngine::AnimatorComponent)
COMPONENT_REGISTER(CoreEngine::AnimatorComponent)

namespace CoreEngine
{
    namespace {
        /// 骨（親→子）を結ぶ線の色
        constexpr Vector3 kBoneColor = { 0.2f, 1.0f, 0.3f };
        /// ジョイント位置を示すマーカーの色
        constexpr Vector3 kJointColor = { 1.0f, 0.9f, 0.2f };
        /// ジョイントマーカーの大きさ [m]
        constexpr float kJointMarkerSize = 0.02f;
        /// 骨はメッシュ内部にあるので深度テストを切って手前に描く（LineManager の depthTest 引数）
        constexpr bool kDrawThroughMesh = false;
    }

    void AnimatorComponent::SetModelPath(const std::string& modelPath)
    {
        modelPath_ = modelPath;
        clipController_.reset();
    }

    void AnimatorComponent::SetController(std::string_view pathOrName)
    {
        controller_.SetPath(pathOrName);
        controllerEntry_.reset();
        bound_ = false;
        if (awoken_) {
            ApplyToRenderer();
        }
    }

    void AnimatorComponent::SaveClipsToJson(json& parameters) const
    {
        if (clips_.empty()) {
            return;
        }
        json clips = json::array();
        for (const AnimationClipDesc& clip : clips_) {
            json entry = { { "name", clip.name } };
            if (!clip.sourceName.empty()) { entry["sourceName"] = clip.sourceName; }
            if (!clip.file.empty()) { entry["file"] = clip.file; }
            clips.push_back(std::move(entry));
        }
        parameters["clips"] = std::move(clips);
    }

    void AnimatorComponent::LoadClipsFromJson(const json& parameters)
    {
        if (!parameters.is_object()) {
            return;
        }
        const auto it = parameters.find("clips");
        if (it == parameters.end() || !it->is_array()) {
            return;
        }

        std::vector<AnimationClipDesc> clips;
        for (const json& entry : *it) {
            if (!entry.is_object()) {
                continue;
            }
            AnimationClipDesc clip;
            clip.name = JsonManager::SafeGet<std::string>(entry, "name", {});
            clip.sourceName = JsonManager::SafeGet<std::string>(entry, "sourceName", {});
            clip.file = JsonManager::SafeGet<std::string>(entry, "file", {});
            if (!clip.name.empty()) {
                clips.push_back(std::move(clip));
            }
        }
        clips_ = std::move(clips);
        clipController_.reset();
    }

    void AnimatorComponent::Awake()
    {
        awoken_ = true;
        ApplyToRenderer();
    }

    void AnimatorComponent::ApplyToRenderer()
    {
        bound_ = false;
        controllerEntry_.reset();
        GameObject* owner = GetOwner();
        auto* modelMgr = FindService<ModelManager>(*this);
        if (!owner || !modelMgr) {
            return;
        }

        const std::shared_ptr<const AnimatorControllerData> controller = ResolveController();
        if (!controller) {
            return;
        }
        std::shared_ptr<const Animation> initialClip = AcquireInitialClip(*controller);

        // 描画はスキニング経路（頂点変形は Skinning.CS.hlsl が行う）。
        // 追加順を問わないよう、既にあれば流し込んで作り直させる。
        if (!modelPath_.empty()) {
            auto* renderer = owner->GetOrAddComponent<MeshRendererComponent>();
            renderer->SetSkinnedModelFile(modelPath_, std::move(initialClip));
            renderer->ReloadFromSpec();
            return;
        }
        if (auto* renderer = owner->GetComponent<MeshRendererComponent>(); renderer && renderer->UseSkinning(std::move(initialClip))) {
            renderer->ReloadFromSpec();
        }
    }

    void AnimatorComponent::ResolveSiblings() const
    {
        CachedSibling(renderer_);
        CachedSibling(transform_);
    }

    void AnimatorComponent::Start()
    {
        ResolveSiblings();
    }

    void AnimatorComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        const std::string_view name{ property.name };
        if (name == "applyRootMotion") {
            runtime_.SetRootMotionEnabled(applyRootMotion_);
            return;
        }
        if (name != "controller" && name != "model") {
            return;
        }
        if (name == "model") {
            clipController_.reset();
        }
        controllerEntry_.reset();
        bound_ = false;
        if (awoken_) {
            ApplyToRenderer();
        }
    }

    std::string AnimatorComponent::ClipModelPath() const
    {
        if (!modelPath_.empty()) {
            return modelPath_;
        }
        ResolveSiblings();
        return renderer_ ? renderer_->GetModelAsset().path : std::string{};
    }

    std::shared_ptr<const AnimatorControllerData> AnimatorComponent::MakeClipController() const
    {
        auto data = std::make_shared<AnimatorControllerData>(AnimatorControllerFormat::MakeEmpty());
        AnimatorLayer& layer = data->layers.front();
        const std::string modelPath = ClipModelPath();
        for (const AnimationClipDesc& desc : clips_) {
            if (data->FindClip(desc.name)) {
                continue;
            }
            AnimatorClip clip;
            clip.id = desc.name;
            clip.file = desc.file.empty() ? modelPath : desc.file;
            clip.source = desc.sourceName;
            data->clips.push_back(std::move(clip));

            AnimatorState state;
            state.name = desc.name;
            state.clip = desc.name;
            layer.states.push_back(std::move(state));
        }
        if (!layer.states.empty()) {
            layer.defaultState = layer.states.front().name;
        }
        return data;
    }

    std::shared_ptr<const AnimatorControllerData> AnimatorComponent::ResolveController() const
    {
        if (controller_.IsSet()) {
            if (!controllerEntry_) {
                controllerEntry_ = AnimatorControllerLibrary::Get().Load(controller_.GetPath());
            }
            return controllerEntry_ ? controllerEntry_->data : nullptr;
        }
        if (clips_.empty()) {
            return nullptr;
        }
        if (!clipController_) {
            clipController_ = MakeClipController();
        }
        return clipController_;
    }

    std::shared_ptr<const Animation> AnimatorComponent::AcquireInitialClip(const AnimatorControllerData& controller) const
    {
        if (controller.layers.empty()) {
            return nullptr;
        }
        const AnimatorLayer& layer = controller.layers.front();
        const AnimatorState* state = layer.FindState(layer.defaultState);
        if (!state && !layer.states.empty()) {
            state = &layer.states.front();
        }
        const AnimatorClip* clip = state ? controller.FindClip(BlendTree::PrimaryClip(controller, *state)) : nullptr;
        auto* modelMgr = FindService<ModelManager>(*this);
        if (!clip || clip->file.empty() || !modelMgr) {
            return nullptr;
        }
        return modelMgr->AcquireClip(clip->file, clip->source);
    }

    void AnimatorComponent::EnsureBound() const
    {
        ResolveSiblings();
        Model* const model = renderer_ ? renderer_->GetModel() : nullptr;
        const ModelResource* const resource = model ? model->GetModelResource() : nullptr;
        const Skeleton* const skeleton =
            model && model->HasSkinCluster() && resource && resource->GetSkeleton() ? &*resource->GetSkeleton() : nullptr;
        SpriteAnimatorComponent* const sprite = skeleton ? nullptr : Sibling<SpriteAnimatorComponent>();
        const bool revisionChanged = controllerEntry_ && controllerEntry_->revision != boundRevision_;
        if (bound_ && model == boundModel_ && skeleton == boundSkeleton_ && sprite == boundSprite_ && !revisionChanged) {
            return;
        }

        bound_ = true;
        boundModel_ = model;
        boundSkeleton_ = skeleton;
        boundSprite_ = sprite;
        const std::shared_ptr<const AnimatorControllerData> controller = ResolveController();
        boundRevision_ = controllerEntry_ ? controllerEntry_->revision : 0;
        const bool spriteClips = sprite && controller &&
            std::any_of(controller->clips.begin(), controller->clips.end(), [](const AnimatorClip& clip) { return clip.IsSprite(); });

        std::vector<std::shared_ptr<const Animation>> clips;
        if (controller) {
            clips = AcquireClips(*controller, FindService<ModelManager>(*this), spriteClips ? sprite : nullptr);
        }
        const GameObject* const owner = GetOwner();
        const std::string ownerName = owner ? owner->GetName() : std::string{};
        runtime_.SetRootMotionEnabled(applyRootMotion_);
        runtime_.SetBlendingEnabled(!spriteClips);
        runtime_.Build(controller, std::move(clips), spriteClips ? &AnimatorRuntime::NoBones() : skeleton, ownerName);

        drivesSprite_ = spriteClips && runtime_.IsReady();
        if (sprite) {
            sprite->SetDriven(drivesSprite_ && IsEnabled());
        }
        if (drivesSprite_) {
            for (const AnimatorClip& clip : controller->clips) {
                if (clip.IsSprite() && !sprite->FindClip(clip.sprite)) {
                    Logger::GetInstance().Warnf(LogCategory::Graphics, "Animator（{}）: スプライトアニメにクリップ「{}」がありません（クリップ「{}」はコマを変えません）",
                        ownerName, clip.sprite, clip.id);
                }
            }
        }
    }

    std::vector<std::shared_ptr<const Animation>> AnimatorComponent::AcquireClips(const AnimatorControllerData& controller,
        ModelManager* models, const SpriteAnimatorComponent* sprite)
    {
        std::vector<std::shared_ptr<const Animation>> clips;
        clips.reserve(controller.clips.size());
        for (const AnimatorClip& clip : controller.clips) {
            if (clip.IsSprite()) {
                const SpriteAnimationClip* const source = sprite ? sprite->FindClip(clip.sprite) : nullptr;
                clips.push_back(source ? std::make_shared<const Animation>(Animation{ SpriteAnimatorComponent::ClipDuration(*source), {} })
                                       : nullptr);
                continue;
            }
            clips.push_back(models && !clip.file.empty() ? models->AcquireClip(clip.file, clip.source) : nullptr);
        }
        return clips;
    }

    void AnimatorComponent::OnEnable()
    {
        if (drivesSprite_) {
            if (SpriteAnimatorComponent* const sprite = Sibling<SpriteAnimatorComponent>()) {
                sprite->SetDriven(true);
            }
        }
    }

    void AnimatorComponent::OnDisable()
    {
        if (drivesSprite_) {
            if (SpriteAnimatorComponent* const sprite = Sibling<SpriteAnimatorComponent>()) {
                sprite->SetDriven(false);
            }
        }
    }

    bool AnimatorComponent::DrivesSprite() const
    {
        EnsureBound();
        return drivesSprite_;
    }

    SpriteAnimatorComponent* AnimatorComponent::GetDrivenSprite() const
    {
        return DrivesSprite() ? Sibling<SpriteAnimatorComponent>() : nullptr;
    }

    void AnimatorComponent::ShowSpriteClip()
    {
        SpriteAnimatorComponent* const sprite = Sibling<SpriteAnimatorComponent>();
        const AnimatorControllerData* const controller = runtime_.GetController();
        const AnimatorRuntime::ClipSample sample = runtime_.GetLayerVisibleClip(0);
        if (!sprite || !controller || sample.clip < 0) {
            return;
        }
        const AnimatorClip& clip = controller->clips[static_cast<size_t>(sample.clip)];
        if (clip.IsSprite()) {
            sprite->ShowClipAt(clip.sprite, sample.time);
        }
    }

    void AnimatorComponent::Update()
    {
        CORE_PROFILE_ZONE("AnimatorComponent::Update");
        EnsureBound();
        if (drivesSprite_) {
            runtime_.Update(Time::DeltaTime() * speed_);
            ShowSpriteClip();
            DispatchEvents();
            return;
        }
        if (!runtime_.IsReady() || !boundModel_) {
            return;
        }

        runtime_.SetRootMotionEnabled(applyRootMotion_);
        runtime_.Update(Time::DeltaTime() * speed_);
        boundModel_->UpdateSkinCluster(runtime_.GetSkeletonSpaceMatrices());
        if (applyRootMotion_) {
            ApplyRootMotion();
        }

        if (skeletonDebugDrawEnabled_) {
            DrawSkeletonDebugLines();
        }
        DispatchEvents();
    }

    void AnimatorComponent::DispatchEvents()
    {
        if (runtime_.GetFiredEvents().empty()) {
            return;
        }
        GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        // 受け取った側が状態を切り替えても配る中身が変わらないよう写してから配る
        dispatching_ = runtime_.GetFiredEvents();
        for (const AnimationEvent& event : dispatching_) {
            owner->DispatchComponentAnimationEvent(event);
        }
        dispatching_.clear();
    }

    void AnimatorComponent::ApplyRootMotion()
    {
        const float deltaTime = Time::DeltaTime();
        GameObject* const owner = GetOwner();
        if (previewing_ || deltaTime <= 0.0f || !transform_ || !owner) {
            return;
        }
        const AnimatorRuntime::RootMotion& motion = runtime_.GetRootMotion();
        const Vector3 world = MathCore::CoordinateTransform::TransformNormal(motion.position, transform_->Get().GetWorldMatrix());
        CharacterControllerComponent* const controller = owner->GetComponent<CharacterControllerComponent>();
        if (controller && controller->IsEnabled()) {
            // 落下はコントローラーが積むので、止まっているフレームも渡す
            controller->SimpleMove(world * (1.0f / deltaTime));
        } else if (motion.position.x != 0.0f || motion.position.z != 0.0f) {
            transform_->ApplyWorldDelta(world);
        }
        if (motion.yaw != 0.0f) {
            const Quaternion turn = MathCore::QuaternionMath::MakeRotateAxisAngle(Vector3{ 0.0f, 1.0f, 0.0f }, motion.yaw);
            transform_->SetRotation(MathCore::QuaternionMath::Normalize(transform_->GetRotation() * turn));
            transform_->SyncWorldMatrix();
        }
    }

    // ===== パラメータ =====

    void AnimatorComponent::SetFloat(const std::string& name, float value) { EnsureBound(); runtime_.SetFloat(name, value); }
    float AnimatorComponent::GetFloat(const std::string& name) { EnsureBound(); return runtime_.GetFloat(name); }
    void AnimatorComponent::SetInt(const std::string& name, int value) { EnsureBound(); runtime_.SetInt(name, value); }
    int AnimatorComponent::GetInt(const std::string& name) { EnsureBound(); return runtime_.GetInt(name); }
    void AnimatorComponent::SetBool(const std::string& name, bool value) { EnsureBound(); runtime_.SetBool(name, value); }
    bool AnimatorComponent::GetBool(const std::string& name) { EnsureBound(); return runtime_.GetBool(name); }
    void AnimatorComponent::SetTrigger(const std::string& name) { EnsureBound(); runtime_.SetTrigger(name); }
    void AnimatorComponent::ResetTrigger(const std::string& name) { EnsureBound(); runtime_.ResetTrigger(name); }

    // ===== 状態 =====

    void AnimatorComponent::Play(const std::string& stateName)
    {
        EnsureBound();
        runtime_.Play(stateName);
    }

    void AnimatorComponent::CrossFade(const std::string& stateName, float seconds)
    {
        EnsureBound();
        runtime_.CrossFade(stateName, seconds);
    }

    const std::string& AnimatorComponent::GetCurrentState() const
    {
        EnsureBound();
        return runtime_.GetCurrentStateName();
    }

    bool AnimatorComponent::IsInState(const std::string& stateName) const
    {
        EnsureBound();
        return runtime_.IsInState(stateName);
    }

    float AnimatorComponent::GetNormalizedTime() const
    {
        EnsureBound();
        return runtime_.GetNormalizedTime();
    }

    bool AnimatorComponent::IsInTransition() const
    {
        EnsureBound();
        return runtime_.IsInTransition();
    }

    // ===== レイヤー =====

    void AnimatorComponent::SetLayerWeight(const std::string& layer, float weight)
    {
        EnsureBound();
        runtime_.SetLayerWeight(runtime_.ResolveLayer(layer), weight);
    }

    float AnimatorComponent::GetLayerWeight(const std::string& layer)
    {
        EnsureBound();
        return runtime_.GetLayerWeight(runtime_.ResolveLayer(layer));
    }

    const std::string& AnimatorComponent::GetLayerState(const std::string& layer)
    {
        EnsureBound();
        return runtime_.GetLayerStateName(runtime_.ResolveLayer(layer));
    }

    bool AnimatorComponent::IsInLayerState(const std::string& layer, const std::string& stateName)
    {
        EnsureBound();
        return runtime_.IsInLayerState(runtime_.ResolveLayer(layer), stateName);
    }

    void AnimatorComponent::PlayInLayer(const std::string& layer, const std::string& stateName)
    {
        EnsureBound();
        runtime_.PlayInLayer(runtime_.ResolveLayer(layer), stateName);
    }

    void AnimatorComponent::CrossFadeInLayer(const std::string& layer, const std::string& stateName, float seconds)
    {
        EnsureBound();
        runtime_.CrossFadeInLayer(runtime_.ResolveLayer(layer), stateName, seconds);
    }

    float AnimatorComponent::GetLayerNormalizedTime(const std::string& layer)
    {
        EnsureBound();
        return runtime_.GetLayerNormalizedTime(runtime_.ResolveLayer(layer));
    }

    std::optional<bool> AnimatorComponent::LoopOverride(bool loop) const
    {
        return controller_.IsSet() ? std::nullopt : std::optional<bool>(loop);
    }

    bool AnimatorComponent::Switch(const std::string& clipName, bool loop)
    {
        EnsureBound();
        return runtime_.Play(clipName, LoopOverride(loop));
    }

    bool AnimatorComponent::SwitchWithBlend(const std::string& clipName, float blendDuration, bool loop)
    {
        EnsureBound();
        return runtime_.CrossFade(clipName, blendDuration, LoopOverride(loop));
    }

    std::vector<std::string> AnimatorComponent::GetClipNames() const
    {
        std::vector<std::string> names;
        const std::shared_ptr<const AnimatorControllerData> controller = ResolveController();
        if (!controller) {
            return names;
        }
        names.reserve(controller->clips.size());
        for (const AnimatorClip& clip : controller->clips) {
            names.push_back(clip.id);
        }
        return names;
    }

    AnimatorRuntime& AnimatorComponent::GetRuntime() const
    {
        EnsureBound();
        return runtime_;
    }

    bool AnimatorComponent::ShowPreviewPose(std::span<const Matrix4x4> matrices)
    {
        EnsureBound();
        const Skeleton* const skeleton = runtime_.IsReady() ? runtime_.GetSkeleton() : nullptr;
        if (!boundModel_ || !skeleton || matrices.size() != skeleton->joints.size()) {
            return false;
        }
        boundModel_->UpdateSkinCluster(matrices);
        previewing_ = true;
        return true;
    }

    bool AnimatorComponent::ShowPreviewSprite(const std::string& spriteClip, float seconds)
    {
        SpriteAnimatorComponent* const sprite = GetDrivenSprite();
        SpriteRendererComponent* const renderer = Sibling<SpriteRendererComponent>();
        if (!sprite || !renderer) {
            return false;
        }
        if (!previewSpriteFrame_) {
            previewSpriteFrame_ = renderer->GetFrame();
        }
        previewing_ = true;
        return sprite->ShowClipAt(spriteClip, seconds);
    }

    void AnimatorComponent::ClearPreviewPose()
    {
        if (!previewing_) {
            return;
        }
        previewing_ = false;
        if (previewSpriteFrame_) {
            if (SpriteRendererComponent* const renderer = Sibling<SpriteRendererComponent>()) {
                renderer->SetFrame(*previewSpriteFrame_);
            }
            previewSpriteFrame_.reset();
            return;
        }
        EnsureBound();
        if (boundModel_ && runtime_.IsReady()) {
            boundModel_->UpdateSkinCluster(runtime_.GetSkeletonSpaceMatrices());
        }
    }

    // ===== ジョイント参照 =====

    const Skeleton* AnimatorComponent::GetSkeleton() const
    {
        EnsureBound();
        return runtime_.IsReady() && !drivesSprite_ ? runtime_.GetSkeleton() : nullptr;
    }

    std::span<const Matrix4x4> AnimatorComponent::GetJointMatrices() const
    {
        EnsureBound();
        return runtime_.IsReady() ? std::span<const Matrix4x4>(runtime_.GetSkeletonSpaceMatrices()) : std::span<const Matrix4x4>{};
    }

    std::vector<Matrix4x4> AnimatorComponent::CollectJointMatrices(const GameObject& object, const Skeleton& skeleton)
    {
        const AnimatorComponent* const animator = object.GetComponent<AnimatorComponent>();
        const std::span<const Matrix4x4> joints = animator ? animator->GetJointMatrices() : std::span<const Matrix4x4>{};
        return (joints.size() == skeleton.joints.size()) ? std::vector<Matrix4x4>(joints.begin(), joints.end())
                                                         : MakeBindPoseJoints(skeleton);
    }

    std::optional<Matrix4x4> AnimatorComponent::GetJointWorldMatrix(const std::string& jointName) const
    {
        const Skeleton* skeleton = GetSkeleton();
        if (!skeleton || !transform_) {
            return std::nullopt;
        }

        auto it = skeleton->jointMap.find(jointName);
        if (it == skeleton->jointMap.end()) {
            return std::nullopt;
        }

        const std::span<const Matrix4x4> matrices = GetJointMatrices();
        const size_t index = static_cast<size_t>(it->second);
        if (index >= matrices.size()) {
            return std::nullopt;
        }

        // 骨の行列はモデルローカル。オブジェクトのワールド行列を掛けて
        // ワールド空間へ変換する（行ベクトル規約なので子 → 親の順で掛ける）。
        return matrices[index] * transform_->Get().GetWorldMatrix();
    }

    std::optional<Vector3> AnimatorComponent::GetJointWorldPosition(const std::string& jointName) const
    {
        const std::optional<Matrix4x4> worldMatrix = GetJointWorldMatrix(jointName);
        if (!worldMatrix) {
            return std::nullopt;
        }
        return MathCore::CoordinateTransform::TransformCoord(Vector3{ 0.0f, 0.0f, 0.0f }, *worldMatrix);
    }

    void AnimatorComponent::DrawSkeletonDebugLines() const
    {
        const Skeleton* skeleton = GetSkeleton();
        if (!skeleton || !transform_) {
            return;
        }
        const std::span<const Matrix4x4> matrices = GetJointMatrices();
        if (matrices.size() != skeleton->joints.size()) {
            return;
        }

        const Matrix4x4 objectWorld = transform_->Get().GetWorldMatrix();
        auto& lineManager = LineManager::GetInstance();

        // ジョイントのワールド座標を一度だけ計算して使い回す
        std::vector<Vector3> jointPositions;
        jointPositions.reserve(skeleton->joints.size());
        for (const Matrix4x4& matrix : matrices) {
            const Matrix4x4 jointWorld = matrix * objectWorld;
            jointPositions.push_back(
                MathCore::CoordinateTransform::TransformCoord(Vector3{ 0.0f, 0.0f, 0.0f }, jointWorld));
        }

        for (const Joint& joint : skeleton->joints) {
            const Vector3& position = jointPositions[joint.index];

            // 親がいれば親との間に骨を描く。ルートは骨の相手がいないので線は引かない。
            // 骨はメッシュの内側にあるため、深度テストを切らないとモデルに隠れて見えない。
            if (joint.parent) {
                lineManager.DrawLine(jointPositions[*joint.parent], position, kBoneColor, 1.0f, kDrawThroughMesh);
            }

            // ジョイント自体の位置がわかるよう小さな十字を描く
            lineManager.DrawCross(position, kJointMarkerSize, kJointColor, 1.0f, kDrawThroughMesh);
        }
    }
}
