#pragma once

#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Math/MathCore.h"
#include "Particle/Emitter/EmitterBase.h"

#include <d3d12.h>
#include <wrl.h>

namespace CoreEngine
{
    class GpuParticleRenderer;

    /// @brief GPU の粒の定数（GpuParticle.hlsli の GpuParticleParams と一致・704 バイト）
    struct GpuParticleParams {
        Matrix4x4 billboardMatrix;   // ビルボード回転（平行移動なし）
        Matrix4x4 viewProjection;

        // ===== フレーム情報 =====
        Vector3 emitterPosition;
        float deltaTime;
        uint32_t emitCount;
        uint32_t bufferCapacity;     // 粒のバッファの容量（フリーリストの容量）
        uint32_t effectiveCapacity;  // 生存数の上限（MainModule.maxParticles）
        uint32_t frameSeed;
        uint32_t reset;
        float gravityModifier;
        uint32_t applyLocalDelta;    // 1 なら生きている粒を localDelta で動かす
        float emitterScale;          // 放出元の大きさ（新しい粒の大きさに掛ける）

        // ===== Main（放出元の時間で決めた始めの値の範囲） =====
        Vector4 startColorMin;
        Vector4 startColorMax;
        Vector3 startSizeMin;
        float startLifetimeMin;
        Vector3 startSizeMax;
        float startLifetimeMax;
        Vector3 startRotation;       // ラジアン
        float startRotationRandomness;
        float startSpeedMin;
        float startSpeedMax;
        float startColorJitter;      // 色のチャンネルごとのばらつき
        uint32_t startSize3D;        // 1 なら大きさを軸ごとに別の乱数で選ぶ
        uint32_t shapeEnabled;
        uint32_t velocityEnabled;
        uint32_t velocityUseRandomDir;
        uint32_t pad1;

        // ===== Shape =====
        Vector3 shapeScale;
        uint32_t shapeType;
        float shapeRadius;
        float shapeInnerRadius;
        float shapeHeight;
        float shapeAngleRad;         // ラジアン
        Vector3 shapeEmissionDirection;
        float shapeRandomPositionRange;
        uint32_t shapeCirclePlane;
        uint32_t shapeEmitFromSurface;
        uint32_t pad2;
        uint32_t pad3;

        // ===== Velocity =====
        Vector3 velocityDirection;
        float velocitySpreadRad;     // velocityDirection のまわりへ散らす円すいの半分の角（ラジアン）
        Vector3 velocityRandomRange;
        uint32_t pad5;

        // ===== Force =====
        Vector3 gravity;
        float drag;
        Vector3 wind;
        uint32_t forceEnabled;
        Vector3 fieldAcceleration;
        uint32_t useAccelerationField;
        Vector3 fieldMin;
        uint32_t pad6;
        Vector3 fieldMax;
        uint32_t pad7;

        // ===== 寿命で変わる値（値は表 gLifetimeTable から引く） =====
        uint32_t colorEnabled;
        uint32_t sizeEnabled;
        uint32_t rotationEnabled;
        uint32_t rotationUse2D;

        // ===== Rotation =====
        Vector3 rotationSpeed3D;
        float rotation2DSpeed;
        Vector3 rotationSpeedRandomness3D;
        float rotation2DSpeedRandomness;
        uint32_t rotationDirectionMode;
        uint32_t velocityAligned;    // 1 なら板ポリを速さの向きに立て、速さに合わせて伸ばす
        uint32_t pad9;
        uint32_t pad10;

        // ===== Noise =====
        Vector3 noisePositionAmount;
        uint32_t noiseEnabled;
        float noiseStrength;
        float noiseFrequency;
        float noiseScrollSpeed;
        uint32_t noiseDamping;

        // ===== 放出元 =====
        Matrix4x4 emitterWorld;      // 新しい粒を置く放出元のワールド行列
        Matrix4x4 localDelta;        // 前のフレームから放出元が動いた分
        Vector4 colorScale;          // 全部の粒の色に掛ける倍率

        // ===== 描画 =====
        Vector3 cameraPosition;      // 速さの向きのビルボードが向くカメラの位置
        float velocityStretch;       // 速さに掛けて縦に足す長さ（秒）

        // ===== 軌道と放射 =====
        Vector3 orbitCenter;          // 回る中心
        uint32_t orbitEnabled;        // 1 なら粒を中心のまわりで回し、中心から離す
        Vector3 orbitAngularVelocity; // 回る速さ（向きが軸・長さがラジアン/秒）
        float orbitRadial;            // 中心から離れる速さ（m/秒）
    };
    static_assert(sizeof(GpuParticleParams) == 752,
        "GpuParticleParams は HLSL 側 GpuParticleParams の 752 バイトレイアウトと一致させること");

    static constexpr Cb::Field kGpuParticleParamsFields[] = {
        CB_FIELD(GpuParticleParams, billboardMatrix), CB_FIELD(GpuParticleParams, viewProjection),
        CB_FIELD(GpuParticleParams, emitterPosition), CB_FIELD(GpuParticleParams, deltaTime),
        CB_FIELD(GpuParticleParams, emitCount), CB_FIELD(GpuParticleParams, bufferCapacity),
        CB_FIELD(GpuParticleParams, effectiveCapacity), CB_FIELD(GpuParticleParams, frameSeed),
        CB_FIELD(GpuParticleParams, reset), CB_FIELD(GpuParticleParams, gravityModifier),
        CB_FIELD(GpuParticleParams, applyLocalDelta), CB_FIELD(GpuParticleParams, emitterScale),
        CB_FIELD(GpuParticleParams, startColorMin), CB_FIELD(GpuParticleParams, startColorMax),
        CB_FIELD(GpuParticleParams, startSizeMin), CB_FIELD(GpuParticleParams, startLifetimeMin),
        CB_FIELD(GpuParticleParams, startSizeMax), CB_FIELD(GpuParticleParams, startLifetimeMax),
        CB_FIELD(GpuParticleParams, startRotation), CB_FIELD(GpuParticleParams, startRotationRandomness),
        CB_FIELD(GpuParticleParams, startSpeedMin), CB_FIELD(GpuParticleParams, startSpeedMax),
        CB_FIELD(GpuParticleParams, startColorJitter), CB_FIELD(GpuParticleParams, startSize3D),
        CB_FIELD(GpuParticleParams, shapeEnabled), CB_FIELD(GpuParticleParams, velocityEnabled),
        CB_FIELD(GpuParticleParams, velocityUseRandomDir), CB_FIELD(GpuParticleParams, pad1),
        CB_FIELD(GpuParticleParams, shapeScale), CB_FIELD(GpuParticleParams, shapeType),
        CB_FIELD(GpuParticleParams, shapeRadius), CB_FIELD(GpuParticleParams, shapeInnerRadius),
        CB_FIELD(GpuParticleParams, shapeHeight), CB_FIELD(GpuParticleParams, shapeAngleRad),
        CB_FIELD(GpuParticleParams, shapeEmissionDirection), CB_FIELD(GpuParticleParams, shapeRandomPositionRange),
        CB_FIELD(GpuParticleParams, shapeCirclePlane), CB_FIELD(GpuParticleParams, shapeEmitFromSurface),
        CB_FIELD(GpuParticleParams, pad2), CB_FIELD(GpuParticleParams, pad3),
        CB_FIELD(GpuParticleParams, velocityDirection), CB_FIELD(GpuParticleParams, velocitySpreadRad),
        CB_FIELD(GpuParticleParams, velocityRandomRange), CB_FIELD(GpuParticleParams, pad5),
        CB_FIELD(GpuParticleParams, gravity), CB_FIELD(GpuParticleParams, drag), CB_FIELD(GpuParticleParams, wind),
        CB_FIELD(GpuParticleParams, forceEnabled), CB_FIELD(GpuParticleParams, fieldAcceleration),
        CB_FIELD(GpuParticleParams, useAccelerationField), CB_FIELD(GpuParticleParams, fieldMin),
        CB_FIELD(GpuParticleParams, pad6), CB_FIELD(GpuParticleParams, fieldMax), CB_FIELD(GpuParticleParams, pad7),
        CB_FIELD(GpuParticleParams, colorEnabled), CB_FIELD(GpuParticleParams, sizeEnabled),
        CB_FIELD(GpuParticleParams, rotationEnabled), CB_FIELD(GpuParticleParams, rotationUse2D),
        CB_FIELD(GpuParticleParams, rotationSpeed3D), CB_FIELD(GpuParticleParams, rotation2DSpeed),
        CB_FIELD(GpuParticleParams, rotationSpeedRandomness3D), CB_FIELD(GpuParticleParams, rotation2DSpeedRandomness),
        CB_FIELD(GpuParticleParams, rotationDirectionMode), CB_FIELD(GpuParticleParams, velocityAligned),
        CB_FIELD(GpuParticleParams, pad9), CB_FIELD(GpuParticleParams, pad10),
        CB_FIELD(GpuParticleParams, noisePositionAmount),
        CB_FIELD(GpuParticleParams, noiseEnabled), CB_FIELD(GpuParticleParams, noiseStrength),
        CB_FIELD(GpuParticleParams, noiseFrequency), CB_FIELD(GpuParticleParams, noiseScrollSpeed),
        CB_FIELD(GpuParticleParams, noiseDamping),
        CB_FIELD(GpuParticleParams, emitterWorld), CB_FIELD(GpuParticleParams, localDelta),
        CB_FIELD(GpuParticleParams, colorScale),
        CB_FIELD(GpuParticleParams, cameraPosition), CB_FIELD(GpuParticleParams, velocityStretch),
        CB_FIELD(GpuParticleParams, orbitCenter), CB_FIELD(GpuParticleParams, orbitEnabled),
        CB_FIELD(GpuParticleParams, orbitAngularVelocity), CB_FIELD(GpuParticleParams, orbitRadial),
    };
    CB_VERIFY_LAYOUT(GpuParticleParams, kGpuParticleParamsFields);
    CB_BIND_HLSL(GpuParticleParams, kGpuParticleParamsFields, "GpuParticleParams");

    /// @brief GPU の粒 1 個の状態（GpuParticle.hlsli の GpuParticle と一致・96 バイト）
    struct GpuParticleData {
        Vector3 position;
        float lifeTime;
        Vector3 velocity;
        float currentTime;
        Vector3 rotation;
        uint32_t seed;
        Vector3 rotationSpeed;
        float pad1;
        Vector3 initialScale;
        float pad2;
        Vector4 initialColor;
    };
    static_assert(sizeof(GpuParticleData) == 96,
        "GpuParticleData は HLSL 側 GpuParticle の 96 バイトレイアウトと一致させること");

    static constexpr Cb::Field kGpuParticleDataFields[] = {
        CB_FIELD(GpuParticleData, position), CB_FIELD(GpuParticleData, lifeTime), CB_FIELD(GpuParticleData, velocity),
        CB_FIELD(GpuParticleData, currentTime), CB_FIELD(GpuParticleData, rotation), CB_FIELD(GpuParticleData, seed),
        CB_FIELD(GpuParticleData, rotationSpeed), CB_FIELD(GpuParticleData, pad1),
        CB_FIELD(GpuParticleData, initialScale), CB_FIELD(GpuParticleData, pad2),
        CB_FIELD(GpuParticleData, initialColor),
    };
    CB_VERIFY_STRIDE(GpuParticleData, kGpuParticleDataFields);

    /// @brief 放出・更新・生存管理・描画データ作りを計算シェーダで行う放出元
    /// @details 粒の生存管理はフリーリスト、描画は ExecuteIndirect、生存数は数フレーム遅れの読み戻しで読む。
    ///          バッファはメインモジュールの最大数に合わせて取り、最大数を変えたら取り直す。
    class GpuEmitter : public EmitterBase
    {
    public:
        /// @brief バッファの容量の上限
        static constexpr uint32_t kMaxParticles = 65536;

        /// @brief バッファの容量の刻み（計算シェーダのグループの大きさ）
        static constexpr uint32_t kCapacityGranularity = 64;

        // カウンタバッファのレイアウト（uint×4）
        static constexpr uint32_t kCounterCount = 4;
        static constexpr uint32_t kCounterFreeTopIndex = 0;
        static constexpr uint32_t kCounterAliveIndex = 1;
        static constexpr uint32_t kCounterDrawIndex = 2;

        // 初期化用アップロードバッファの中の位置（GPU の初期化はコピーで行う）
        static constexpr uint64_t kInitArgsOffset = 0;      // D3D12_DRAW_ARGUMENTS {6,0,0,0}
        static constexpr uint64_t kInitCountersOffset = 16; // {容量, 0, 0, 0}
        static constexpr uint64_t kInitFreeListOffset = 32; // {0, 1, ..., 容量-1}

        GpuEmitter();
        ~GpuEmitter() override;

        ParticleBackend GetBackend() const override { return ParticleBackend::GPU; }

        bool Initialize(const EmitterServices& services) override;

        /// @brief 再生の時間と放出数を進める（粒の更新は描くときに GPU で行う）
        void Tick(float deltaTime) override;

        /// @brief 定数を書き、レンダラーに放出・更新のディスパッチと描画を任せる
        void Draw(const DrawViewInfo& view) override;

        RenderPassType GetRenderPassType() const override { return RenderPassType::GpuParticle; }

        /// @brief 次に描くときにバッファを初期化して全部の粒を消す
        void Clear() override { resetPending_ = true; }

        void Emit(uint32_t count) override;

        uint32_t GetAliveCount() const override { return readbackData_ ? readbackData_[kCounterAliveIndex] : 0; }

        bool IsFinished() const override;

        // ===== レンダラーが読む値 =====

        /// @brief 今フレームの放出数
        uint32_t GetEmitCount() const { return emitCountThisFrame_; }

        /// @brief バッファの容量（Update の走査範囲）
        uint32_t GetCapacity() const { return capacity_; }

        /// @brief 初期化ディスパッチが必要か
        bool IsResetPending() const { return resetPending_; }

        /// @brief 初期化ディスパッチの完了をレンダラーが知らせる
        void ClearResetPending() { resetPending_ = false; }

        /// @brief 今フレームの定数の GPU アドレス（そのフレームの記録中だけ有効）
        D3D12_GPU_VIRTUAL_ADDRESS GetParamsGPUAddress() const { return paramsAddress_; }

        /// @brief 寿命で変わる値の表（このフレームの UploadRing に置いた 64 行）
        D3D12_GPU_VIRTUAL_ADDRESS GetLifetimeTableGPUAddress() const { return lifetimeTableAddress_; }

        ID3D12Resource* GetParticleResource() const { return particleResource_.Get(); }
        ID3D12Resource* GetInstancingResource() const { return instancingResource_.Get(); }
        ID3D12Resource* GetCounterResource() const { return counterResource_.Get(); }
        ID3D12Resource* GetArgsResource() const { return argsResource_.Get(); }
        ID3D12Resource* GetFreeListResource() const { return freeListResource_.Get(); }

        GpuResource& Instancing() { return instancingResource_; }
        GpuResource& Counter() { return counterResource_; }
        GpuResource& Args() { return argsResource_; }
        GpuResource& FreeList() { return freeListResource_; }
        ID3D12Resource* GetUploadInitResource() const { return uploadInitResource_.Get(); }
        ID3D12Resource* GetReadbackResource() const { return readbackResource_.Get(); }

        D3D12_GPU_DESCRIPTOR_HANDLE GetParticleUavHandleGPU() const { return particleUavGPU_.Gpu(); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetCounterUavHandleGPU() const { return counterUavGPU_.Gpu(); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetFreeListUavHandleGPU() const { return freeListUavGPU_.Gpu(); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetInstancingUavHandleGPU() const { return instancingUavGPU_.Gpu(); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetInstancingSrvHandleGPU() const { return instancingSrvGPU_.Gpu(); }

        // ===== 統計（読み戻し。数フレーム遅れ） =====

        /// @brief フリーリストの残数
        uint32_t GetFreeCount() const { return readbackData_ ? readbackData_[kCounterFreeTopIndex] : 0; }

        /// @brief 生存数の上限（MainModule.maxParticles を容量の範囲に収めた値）
        uint32_t GetEffectiveCapacity() const;

    private:
        /// @brief 最大数に合わせたバッファの容量
        uint32_t ComputeCapacity() const;

        /// @brief 容量 capacity_ の GPU バッファ・UAV / SRV・読み戻しを作る
        /// @return 作れたら true
        bool CreateGpuResources();

        /// @brief GPU バッファと UAV / SRV を、描画中のフレームが終わってから返すよう預ける
        void ReleaseGpuResources();

        /// @brief UAV 付きの DEFAULT ヒープのバッファを作る
        Microsoft::WRL::ComPtr<ID3D12Resource> CreateUavBuffer(ID3D12Device* device, size_t sizeInBytes);

        Microsoft::WRL::ComPtr<ID3D12Resource> particleResource_;   // GpuParticleData × 容量
        GpuResource counterResource_;    // uint × 4（freeTop / alive / draw）
        GpuResource freeListResource_;   // uint × 容量（死んだ枠の山）
        GpuResource instancingResource_; // ParticleForGPU × 容量（生きている粒だけ詰める）
        GpuResource argsResource_;       // D3D12_DRAW_ARGUMENTS（ExecuteIndirect）
        Microsoft::WRL::ComPtr<ID3D12Resource> uploadInitResource_; // 初期化のコピー元（引数・カウンタ・フリーリスト）
        Microsoft::WRL::ComPtr<ID3D12Resource> readbackResource_;   // カウンタの読み戻し（統計）
        uint32_t* readbackData_ = nullptr;                          // readbackResource_ を開いたまま持つ

        GpuParticleParams params_{};
        D3D12_GPU_VIRTUAL_ADDRESS paramsAddress_ = 0;
        D3D12_GPU_VIRTUAL_ADDRESS lifetimeTableAddress_ = 0;

        UniqueDescriptor particleUavGPU_;
        UniqueDescriptor counterUavGPU_;
        UniqueDescriptor freeListUavGPU_;
        UniqueDescriptor instancingUavGPU_;
        UniqueDescriptor instancingSrvGPU_;

        GraphicsCore* graphics_ = nullptr;
        GpuParticleRenderer* renderer_ = nullptr;

        uint32_t capacity_ = 0;
        bool resetPending_ = true;
        uint32_t emitCountThisFrame_ = 0;
        uint32_t pendingEmitCount_ = 0;
        float pendingDeltaTime_ = 0.0f;
        Matrix4x4 pendingLocalDelta_ = MathCore::Matrix::Identity();
        bool hasPendingLocalDelta_ = false;
        uint32_t frameSeed_ = 0;
        uint32_t framesSinceEmit_ = 0;
    };
}
