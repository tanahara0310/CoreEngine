#pragma once

#ifdef CORE_EDITOR

#include "GameObject/ObjectId.h"
#include "Math/MathCore.h"

#include <string>

namespace CoreEngine
{
    class EmitterBase;
    class GameObjectManager;
    class VisualEffectComponent;
}

namespace CoreEngine::Editor
{
    struct VfxEditorDocument;

    /// @brief VFX エディタのプレビュー：開いているシーンへ、保存しない・Hierarchy に出さないオブジェクトを置いて再生する
    /// @details 停止中も再生中も、窓が渡す経過時間で進める（オブジェクトの Update では進めない）。
    ///          中身が変わったら、放出元を残せるときは値だけ移し、残せないときは作り直して頭から流す。
    class VfxPreview
    {
    public:
        /// @brief 開いているタブのエフェクトで毎フレーム呼ぶ
        /// @param deltaTime 進める秒数（止めているときは 0）
        void Update(VfxEditorDocument& document, float deltaTime);

        /// @brief 置いたオブジェクトを消す
        void Remove();

        /// @brief シーンに触らずに、置いた先を忘れる（窓を終えるとき）
        void Forget();

        /// @brief 今のプレビューの部品（無ければ nullptr）
        VisualEffectComponent* Component() const;

        /// @brief 中身の放出元の番号から、プレビューの放出元を引く（無ければ nullptr）
        EmitterBase* FindEmitter(size_t descIndex) const;

        /// @brief プレビューを出している位置
        const Vector3& GetPosition() const { return position_; }

    private:
        /// @brief 置き場所の位置を求める
        static Vector3 ComputePlacePosition(const VfxEditorDocument& document);

        /// @brief オブジェクトを作る（作れなければ nullptr）
        VisualEffectComponent* Create(GameObjectManager& objects);

        GameObjectManager* objects_ = nullptr;
        ObjectId object_{};
        const void* document_ = nullptr;
        std::string appliedText_;
        Vector3 position_ = { 0.0f, 0.0f, 0.0f };
        float finishedTime_ = 0.0f;  ///< 終わってから経った秒数
    };
}

#endif // CORE_EDITOR
