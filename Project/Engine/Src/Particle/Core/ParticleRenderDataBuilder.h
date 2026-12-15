#pragma once

#include "Math/MathCore.h"
#include "ParticleResourceManager.h"  // ParticleForGPU定義のため
#include <cstdint>
#include <span>
#include <vector>

namespace CoreEngine
{
// 前方宣言
class Camera;
class ParticleLifetimeTable;
struct Particle;
struct ParticleForGPU;
struct ParticleRibbon;

/// @brief ビルボードタイプ
enum class BillboardType {
    None,           // ビルボード無効
    ViewFacing,     // カメラに向く
    YAxisOnly,      // Y軸のみ固定
    ScreenAligned,  // スクリーン平行
    VelocityAligned // 速さの向きに立て、速さに合わせて伸ばす
};

/// @brief 描画データの作り方
struct ParticleRenderOptions {
    BillboardType billboard = BillboardType::ViewFacing;
    float velocityStretch = 0.0f;       ///< 速さの向きのビルボードで、速さに掛けて縦に足す長さ（秒）
    std::span<const uint32_t> order;    ///< 描く粒の番号の並び（空なら粒の並びのまま）
    const ParticleLifetimeTable* lifetime = nullptr; ///< 材質へ渡す 2 つの値を引く表（無ければ 0）
};

/// @brief パーティクルの描画データビルダー
/// GPU送信データの準備とビルボード計算を担当
class ParticleRenderDataBuilder {
public:
    ParticleRenderDataBuilder() = default;
    ~ParticleRenderDataBuilder() = default;

    /// @brief 描画データを準備
    /// @param instancingData GPU 送信データ（出力）
    /// @return 準備したインスタンス数
    uint32_t BuildRenderData(
        const std::vector<Particle>& particles,
        const Camera* camera,
        const ParticleRenderOptions& options,
        ParticleForGPU* instancingData,
        uint32_t maxInstances
    );

    /// @brief リボンの点の描画データを作る（Particle.hlsli の「リボンの点」の形）
    /// @param particles 生まれた順の粒（多すぎるときは新しい方から maxInstances 個）
    /// @param options 色・寿命・材質の値の作り方（ビルボードと並びは使わない）
    /// @param ribbon UV の貼り方
    /// @return 書いた点の数（2 つ未満なら 0）
    uint32_t BuildRibbonData(
        const std::vector<Particle>& particles,
        const Camera* camera,
        const ParticleRenderOptions& options,
        const ParticleRibbon& ribbon,
        ParticleForGPU* instancingData,
        uint32_t maxInstances
    );

    /// @brief ビュー行列からカメラの位置を取る
    static Vector3 CameraPositionFromView(const Matrix4x4& viewMatrix);

    /// @brief 粒の番号を、カメラから遠い順に並べる
    /// @param order 並べた番号（出力）
    static void SortFarToNear(const std::vector<Particle>& particles, const Vector3& cameraPosition,
        std::vector<uint32_t>& order);

    /// @brief 速さの向きに立てた板ポリの行列（GpuParticleUpdate.CS.hlsl の同じ名前の関数と同じ式）
    /// @param velocity 粒が動く速さ
    /// @param world 作った行列（出力）
    /// @return 速さが無いか、速さがカメラの向きと重なるときは false
    static bool MakeVelocityAlignedMatrix(const Vector3& position, const Vector3& velocity, const Vector3& scale,
        const Vector3& cameraPosition, float velocityStretch, Matrix4x4& world);

    /// @brief ビルボードなし（モデルパーティクル）のワールド行列を作る
    /// @param particle パーティクル
    /// @return ワールド行列
    /// @note TLAS インスタンス構築（RayTracingSubsystem）からも呼ぶため公開している。
    ///       影と見た目がずれないよう、行列の式はここ 1 箇所に保つこと。
    static Matrix4x4 MakeModelParticleWorldMatrix(const Particle& particle);

    /// @brief ビルボード行列を作成
    /// @param viewMatrix ビュー行列
    /// @param type ビルボードタイプ
    /// @return ビルボード行列（平行移動なし）
    static Matrix4x4 CreateBillboardMatrix(const Matrix4x4& viewMatrix, BillboardType type);

private:
    /// @brief 帯の点ごとの幅の向きを ribbonSides_ へ書く
    /// @param points 帯の点（古い順）
    /// @return 幅の向きが 1 つも決まらなければ false
    bool BuildRibbonSides(std::span<const Particle> points, const ParticleRibbon& ribbon, const Vector3& cameraPosition);

    /// @brief 粒の色・寿命・材質の値を描画データへ書く
    static void WriteParticleValues(const Particle& particle, const ParticleRenderOptions& options, ParticleForGPU& instance);

    /// @brief ワールド行列を計算
    /// @param particle パーティクル
    /// @param options 描画データの作り方
    /// @param billboardMatrix ビルボード行列
    /// @param cameraPosition カメラの位置
    /// @return ワールド行列
    Matrix4x4 CalculateWorldMatrix(
        const Particle& particle,
        const ParticleRenderOptions& options,
        const Matrix4x4& billboardMatrix,
        const Vector3& cameraPosition
    );

    std::vector<Vector3> ribbonSides_;  ///< リボンの点ごとの帯の横の向き（作る間だけ使う）
    std::vector<uint8_t> ribbonSideValid_;
};

} // namespace CoreEngine
