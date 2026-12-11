#pragma once

#include <cstdint>
#include <vector>

#include "Math/Matrix/Matrix4x4.h"
#include "Math/Geometry/Shapes.h"   // BoundingBox（= Geometry::AABB）の実体

/// @brief モデル1インスタンス分の可視性評価（LOD選択・Hi-Zオクルージョン判定）
/// @details Model からレンダリング最適化の実装詳細（Hi-Zのスロット管理・
///          画面占有率しきい値・デバッグトグル）を分離するための評価層。
///          Model はこのクラスの問い合わせ結果（LOD段・サブメッシュ可視）だけを使う。

namespace CoreEngine
{
    class Camera;
    class ModelResource;
    class HiZOcclusionSystem;
    struct Frustum;

    /// @brief モデル 1 体の可視判定（視錐台カリングと Hi-Z オクルージョン）をまとめる
    class ModelVisibility {
    public:
        ModelVisibility() = default;

        /// @brief デストラクタ（Hi-Z の判定スロットを返却する）
        ~ModelVisibility();

        // Hi-Z 判定スロットの所有権が曖昧になるためコピー・ムーブ禁止
        ModelVisibility(const ModelVisibility&) = delete;
        ModelVisibility& operator=(const ModelVisibility&) = delete;

        /// @brief 画面の占める割合（外接球の半径が画面の半分の高さに対して占める割合）がこれ未満なら LOD1
        static constexpr float kLod1CoverageThreshold = 0.75f;
        /// @brief 画面の占める割合がこれ未満なら LOD2
        static constexpr float kLod2CoverageThreshold = 0.35f;

        /// @brief LOD 段を決定する（デバッグトグル・強制LOD込み）
        /// @details 画面占有率ベース: 距離でなく「画面をどれだけ占めるか」で決めるため、
        ///          カメラを近づければ自然にフル詳細へ、遠ざかるほど低ポリへ切り替わる。
        ///          返り値は SubMeshData::GetLod でクランプされる前提。
        /// @param boundsPadding 境界を広げる量 [m]（頂点を動かすマテリアルのぶん）
        static uint32_t SelectLod(const ModelResource& resource, const Matrix4x4& worldMatrix,
            const Camera* camera, float boundsPadding = 0.0f);

        /// @brief ワールドの AABB を各軸 padding [m] ずつ広げる（無効な AABB はそのまま）
        static BoundingBox PadBounds(const BoundingBox& bounds, float padding);

        /// @brief オブジェクト単位の視錐台カリング判定（デバッグトグル込み）
        /// @param frustum ViewInfo が保持する視錐台（フレーム先頭で 1 回だけ抽出済み）
        /// @return 描画すべきなら true（視錐台の完全外側なら false。無効 AABB は安全側で可視）
        static bool IsModelInView(const Frustum& frustum, const BoundingBox& worldBounds);

        /// @brief フレームのオクルージョン判定を準備する（モデル単位で Draw 毎に呼ぶ）
        /// @param hiZ Hi-Zオクルージョンカリングシステム（nullptr なら判定なし = 常に可視）
        /// @param eligible 判定対象パスか（メイン GameView の GBuffer 構築時のみ true）
        /// @param boundsPadding サブメッシュの境界を広げる量 [m]
        /// @details eligible=false または Hi-Z が収集無効なら、以後 IsSubMeshVisible は常に true。
        ///          サブメッシュ数が変わった場合（リロード等）はスロットを登録し直す。
        void BeginOcclusionQuery(HiZOcclusionSystem* hiZ,
            const ModelResource& resource, const Matrix4x4& worldMatrix,
            const Matrix4x4& viewProjection, bool eligible, float boundsPadding = 0.0f);

        /// @brief サブメッシュの AABB を判定対象へ登録し、前々フレームの遮蔽結果を返す
        /// @details 遮蔽スキップ中も AABB を毎フレーム登録し続け、再可視化の判定対象から外さない。
        /// @return 描画すべきなら true（遮蔽中なら false）
        bool IsSubMeshVisible(uint32_t subMeshIndex);

    private:
        // スロット登録先の Hi-Z システム（初回 BeginOcclusionQuery で確定。
        // デストラクタのスロット返却に使うため、Model より長寿命であること）
        HiZOcclusionSystem* hiZ_ = nullptr;

        // BeginOcclusionQuery で確定するフレーム内状態
        const ModelResource* resource_ = nullptr;
        Matrix4x4 worldMatrix_{};
        float boundsPadding_ = 0.0f;
        bool active_ = false;

        // Hi-Z の判定スロット ID（サブメッシュ単位。添字はサブメッシュに一致）
        // 要素は HiZOcclusionSystem::kInvalidId = 未登録。初回問い合わせ時に遅延登録する
        std::vector<uint32_t> occlusionIds_;
    };
}
