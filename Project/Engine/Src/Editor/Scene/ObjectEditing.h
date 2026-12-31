#pragma once

#ifdef CORE_EDITOR

#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace CoreEngine
{
    class GameObject;
    class GameObjectManager;
    class LightComponent;

    namespace Reflection
    {
        struct AssetRefValue;
    }

    /// @brief エディタからオブジェクトを作る・複製する・消す・名前と有効を変える操作（どれも Undo に積む）
    namespace ObjectEditing
    {
        /// @brief 操作に要るもの
        struct Context
        {
            /// @brief 操作するシーンのオブジェクト
            GameObjectManager* manager = nullptr;

            /// @brief オブジェクトに削除の印を付ける直前に呼ぶ（選択の解除などに使う）
            std::function<void(const GameObject&)> beforeDestroy;
        };

        /// @brief エディタで新しく作るオブジェクトの保存キー（ファイル名と ID の元）を作る
        /// @details 名前の英数字と `-` を残し、ほかの人が作ったものと重ならない印を付ける
        ///          （例：「Enemy (1)」→「Enemy_1_7f3a91c2」）。
        std::string MakeNewObjectKey(const std::string& name);

        /// @brief 複製・削除できるか
        /// @param reason できないときの理由を書く先（要らなければ nullptr）
        /// @note 保存形から作り直せるものだけを扱う。コードが付けたコンポーネントを持つものは、
        ///       コードが作ったオブジェクトとみなして扱わない。
        bool CanDuplicateOrDelete(const GameObject& object, std::string* reason = nullptr);

        /// @brief 複製・プレハブへの保存の対象になる子孫を集める（root は含めない。親が子より先）
        /// @note 複製・削除できない物と、その子孫は入れない。
        std::vector<GameObject*> CollectRestorableDescendants(const GameObjectManager& manager, const GameObject& root);

        /// @brief 作る UI の種類
        enum class UIElementKind
        {
            Text,   ///< UI テキスト
            Image,  ///< UI 画像
            Button, ///< UI ボタン（文字を子に持つ）
            Panel,  ///< 親いっぱいに伸ばした UI 画像
            ScrollView, ///< マスクした窓と縦に並べる中身・項目・スクロールバー
            Dropdown,   ///< 押す所・今の値の文字・矢印と、隠した一覧のひな形
            InputField, ///< 枠・文字の場所（マスク）・打った文字・置き文字
        };

        /// @brief 作るパーティクルの種類
        enum class ParticleKind
        {
            Cpu,    ///< パーティクル（CPU で更新）
            Gpu,    ///< GPU パーティクル
        };

        /// @brief Transform だけを持つ空のオブジェクトを作る
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateEmpty(const Context& context, const Vector3& position);

        /// @brief Transform だけを持つ、名前のとおりのオブジェクトを作る（同じ名前があっても番号を足さない）
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateNamed(const Context& context, const std::string& name, const Vector3& position);

        /// @brief プレハブからオブジェクトを作る
        /// @param prefabPath プロジェクトの根からの相対パス
        /// @return 作ったオブジェクト（プレハブを読めなければ nullptr）
        GameObject* InstantiatePrefab(const Context& context, const std::string& prefabPath, const std::string& name);

        /// @brief プレハブから根と子を作り、まとめて 1 回の Undo にする
        /// @return 作った根（プレハブを読めなければ nullptr）
        GameObject* InstantiatePrefab(const Context& context, const Reflection::AssetRefValue& prefab,
                                      const std::string& name);

        /// @brief Transform とパーティクルを持つオブジェクトを作る
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateParticle(const Context& context, ParticleKind kind, const Vector3& position);

        /// @brief Transform とエフェクト（VisualEffect）を持つオブジェクトを作る
        /// @param baseName 名前（同じ名前があれば番号を足す）
        /// @param effectPath 再生するエフェクトのアセットのパス（空なら指さない）
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateVisualEffect(const Context& context, const std::string& baseName, const std::string& effectPath,
                                       const Vector3& position);

        /// @brief Transform と局所の霧（FogVolume）を持つオブジェクトを作る
        /// @param groundPosition 形の底の中心を置く所
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateFogVolume(const Context& context, const Vector3& groundPosition);

        /// @brief Transform と水たまりの範囲（RainPuddleVolume）を持つオブジェクトを作る
        /// @param groundPosition 箱の中心を合わせる地面の位置
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreatePuddleVolume(const Context& context, const Vector3& groundPosition);

        /// @brief Transform と四角い布（ClothSheet・Cloth）を持つオブジェクトを作る
        /// @param groundPosition 布の下の辺の真ん中を置く所
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateCloth(const Context& context, const Vector3& groundPosition);

        /// @brief Transform とライト（Light）を持つオブジェクトを、parent の子に作る
        /// @param baseName 名前（同じ名前があれば番号を足す）
        /// @param world 置く場所と向き（+Z = 光の向き）
        /// @param setup ライトの値を入れる処理
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateLight(const Context& context, GameObject& parent, const std::string& baseName,
                                const Matrix4x4& world, const std::function<void(LightComponent&)>& setup);

        /// @brief Transform とデカール（Decal）を持つオブジェクトを、「デカール」という親の下に作る（親が無ければ一緒に作る）
        /// @param baseName 名前（同じ名前があれば番号を足す）
        /// @param decalPath 貼る見た目のアセットのパス（空なら指さない）
        /// @param world 箱の中心と向き（MakeDecalMatrix で作る）
        /// @param size 箱の幅・高さ・奥行き [m]
        /// @param cell 並べた絵のうち、使う絵の番号
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateDecal(const Context& context, const std::string& baseName, const std::string& decalPath,
                                const Matrix4x4& world, const Vector3& size, int cell);

        /// @brief Transform とスプライト描画を持つオブジェクトを作る
        /// @param baseName 名前（同じ名前があれば番号を足す）
        /// @param texturePath 貼るテクスチャのアセットのパス
        /// @param pixelsPerUnit テクスチャの何ピクセルを 1 単位にするか（無ければスプライト描画の既定）
        /// @return 作ったオブジェクト（作れなければ nullptr）
        GameObject* CreateSprite(const Context& context, const std::string& baseName, const std::string& texturePath,
                                 std::optional<float> pixelsPerUnit, const Vector3& position);

        /// @brief UI のオブジェクトを画面の中央に作る
        /// @details ボタンは文字のオブジェクトを子に作り、1 回の Undo で両方消える。
        /// @return 作ったオブジェクト（ボタンなら親のボタン。作れなければ nullptr）
        GameObject* CreateUI(const Context& context, UIElementKind kind);

        /// @brief child を parent の UI の子にできるか（parent が nullptr なら親を外せるか）
        /// @details どちらかが UI でない・自分か自分の子孫を親にする・今と同じなら false。
        bool CanSetUIParent(const GameObject& child, const GameObject* parent);

        /// @brief UI の親を付け替えて Undo に積む（画面上の位置・回転・大きさは保つ）
        /// @param parent 新しい親（nullptr で親を外す）
        /// @return 付け替えたら true
        bool SetUIParent(GameObject& child, GameObject* parent);

        /// @brief child を parent の Transform の子にできるか（parent が nullptr なら親を外せるか）
        /// @details どちらかが Transform を持たない・自分か自分の子孫を親にする・今と同じ・プレハブの中の子なら false。
        bool CanSetTransformParent(const GameObject& child, const GameObject* parent);

        /// @brief Transform の親を付け替えて Undo に積む（ワールドの位置・回転・大きさは保つ）
        /// @param parent 新しい親（nullptr で親を外す）
        /// @return 付け替えたら true
        bool SetTransformParent(GameObject& child, GameObject* parent);

        /// @brief オブジェクトを、Transform と UI トランスフォームの子孫ごと複製する（1 回の Undo で消える）
        /// @details 名前は「名前 (1)」にし、位置は 3D なら X へ 1、UI なら右下へ 10px ずらす。
        ///          複製の中で互いを指す参照は複製どうしへ付け替える。プレハブの根は同じプレハブの根として、
        ///          プレハブの子は根も一緒に複製したときだけプレハブの子として複製する。
        /// @return 複製したオブジェクト（複製できなければ nullptr）
        GameObject* Duplicate(const Context& context, const GameObject& source);

        /// @brief 削除できるか
        /// @param reason できないときの理由を書く先（要らなければ nullptr）
        /// @note `CanDuplicateOrDelete` に加えて、置いた物の中のプレハブの子は消せない。
        bool CanDelete(const GameObject& object, std::string* reason = nullptr);

        /// @brief オブジェクトを、Transform と UI トランスフォームの子孫ごと消す（1 回の Undo で戻る）
        /// @return 消したら true
        /// @note Undo で、同じ ID・保存キー・値のオブジェクトを作り直す。
        ///       作り直せない子孫（保存しないもの・コードが作ったもの）は、Undo で戻らない。
        bool DeleteWithDescendants(const Context& context, GameObject& object);

        /// @brief 名前を after にし、before からの変更として Undo に積む
        /// @param before 変える前の名前（入力欄で打っている間に書き換えた分を 1 回の操作にまとめるときは、打ち始める前の名前）
        /// @return 積んだら true（before と after が同じなら積まない）
        bool Rename(GameObject& object, const std::string& before, const std::string& after);

        /// @brief 有効・無効を切り替えて Undo に積む
        /// @return 積んだら true（今と同じなら何もしない）
        bool SetActive(GameObject& object, bool active);

        /// @brief タグを変えて Undo に積む
        /// @return 積んだら true（今と同じなら何もしない）
        bool SetTag(GameObject& object, const std::string& tag);

        /// @brief Game ビューのクリックで選ぶかを切り替えて Undo に積む
        /// @return 積んだら true（今と同じなら何もしない）
        bool SetPickable(GameObject& object, bool pickable);
    }
}

#endif // CORE_EDITOR
