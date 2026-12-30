#pragma once
#include "../RenderingTechniqueBase.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/RHI/Resource/PerFrameConstants.h"
#include "Camera/CameraStructs.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"
#include <d3d12.h>

namespace CoreEngine
{
    class AtmosphereManager;
    class WaterShoreMeshDisplacement;
    struct WaterSurfaceData;
    class LightManager;

    /// @brief Deferred Lighting レンダリング技術
    /// @details GBufferからPBRディファードライティングを計算
    ///          LightManager（4種ライト）/ RT シャドウ / 空アンビエント（大気散乱）を統合
    class DeferredLightingTechnique : public RenderingTechniqueBase {
    public:
        static constexpr uint32_t kMaxRTShadowLights = 4;
        static constexpr uint32_t kMaxRTLocalShadowLights = 4;
        static constexpr uint32_t kNoRTLocalShadowKey = 0xFFFFFFFFu;

        /// @brief 局所ライトの影の枠に割り当てたライト（HLSL 側 RTLocalShadowSlots と一致させること）
        /// @details 値はライトの表の行の番号。kNoRTLocalShadowKey の枠は使わない
        struct RTLocalShadowSlots {
            uint32_t key0 = kNoRTLocalShadowKey;
            uint32_t key1 = kNoRTLocalShadowKey;
            uint32_t key2 = kNoRTLocalShadowKey;
            uint32_t key3 = kNoRTLocalShadowKey;
        };

        /// @brief コースティクスのデバッグ表示＋水中ライティング設定（HLSL 側 WaterCausticsDebug と一致させること）
        /// @details waterVolumeEnabled=1 のとき、水中ピクセルのメインライト直接光を
        ///          コースティクス（完全な透過直接光）で置換し、アンビエントを Beer–Lambert で
        ///          減衰させる。これにより海底が「水なしの直射日光＋コースティクス加算」を
        ///          受ける二重計上を排除する。RT コースティクスが有効なフレームのみ立てる。
        struct WaterCausticsDebugSettings {
            uint32_t debugViewMode = 0;
            float debugDisplayScale = 1.0f;
            uint32_t waterVolumeEnabled = 0;
            float waterHeight = 0.0f;
            float regionCenterXZ[2] = {};
            float regionHalfExtentXZ[2] = {};
            float absorptionCoeff[3] = {};
            float padding0 = 0.0f;
        };

        /// @brief 濡れ跡（水が引いたあとの濡れた面）の定数（HLSL 側 WetSurfaceConstants と一致させること）
        /// @details 今の水面から上へ等間隔に並べた濡れ具合を、面の高さで引く（WetSurface.hlsli）。
        ///          swashEnabled が 1 のときは、岸の格子の浜を上がった膜の濡れ跡（SetSwashWetnessHandle）も面のワールド XZ で読む
        struct WetSurfaceConstants {
            uint32_t enabled = 0;            ///< 1 = 濡れ跡を描く
            float bottomHeight = 0.0f;       ///< 表の下端（今の水面の高さ）[m]
            float samplesPerMeter = 0.0f;    ///< 1 m あたりの標本の数
            uint32_t swashEnabled = 0;       ///< 1 = 浜を上がった膜の濡れ跡を読む
            float regionCenterXZ[2] = {};    ///< 水面の範囲の中心
            float regionHalfExtentXZ[2] = {};///< 水面の範囲の半分の幅
            float swashOriginXZ[2] = {};     ///< 浜を上がった膜の濡れ跡のテクセル (0, 0) のワールド XZ [m]
            float swashTexelsPerMeter = 0.0f;///< 浜を上がった膜の濡れ跡の 1 m あたりのテクセル数
            float swashRestHeight = 0.0f;    ///< 今の静水面の高さ [m]
            Vector4 wetness[16] = {};        ///< 下端から上へ並べた濡れ具合（4 つずつ詰める）
        };

        /// @brief 濡れ跡を差すための値（DeferredLighting と物の映り込みで共有する）
        struct WetSurfaceBinding {
            WetSurfaceConstants constants;
            D3D12_GPU_DESCRIPTOR_HANDLE swashWetness{}; ///< 浜を上がった膜の濡れ跡（0 = 読まない）
        };

        /// @brief 今フレームの濡れ跡の値を水面から決める（水面が無ければ無効）
        static WetSurfaceBinding ResolveWetSurface(
            const WaterSurfaceData* surface, const WaterShoreMeshDisplacement* displacement);

        /// @brief 空の環境光（Sky Irradiance SH / 空スペキュラ IBL）の有効状態と強度（HLSL 側 SkyAmbientParams と一致させること）
        struct SkyAmbientParams {
            uint32_t enabled = 0;
            float scale = 0.0f;
            uint32_t specularEnabled = 0; ///< 1 = 空スペキュラIBL（空＋雲キューブマップの環境反射）有効
            float padding = 0.0f;
        };

        /// @brief 空の環境光を差すための値（DeferredLighting と前方描画で共有する）
        struct SkyAmbientBinding {
            SkyAmbientParams params;
            D3D12_GPU_DESCRIPTOR_HANDLE irradianceSH{}; ///< 0 = 差さない
            D3D12_GPU_DESCRIPTOR_HANDLE specularMap{};  ///< 0 = 差さない
        };

        /// @brief 今フレームの空の環境光の値を大気から決める（大気が無ければ無効）
        static SkyAmbientBinding ResolveSkyAmbient(AtmosphereManager* atmosphere);

        /// @brief 動く光の照り返し（DDGI）を差すための値
        /// @details screen が 0 なら読まない（画像は 1×1 の白を差す）
        struct DDGIBinding {
            D3D12_GPU_DESCRIPTOR_HANDLE screen{}; ///< 画素ごとの照り返し（DDGIScreenPass が書く）
            float intensity = 1.0f;               ///< 照り返しの強さ
            uint32_t debugView = 0;               ///< 1 = 白い面が環境光の拡散で受ける明るさだけを出す / 2 = 読んでいる段を色で出す
        };

        DeferredLightingTechnique() = default;
        ~DeferredLightingTechnique() override = default;

        void Initialize(GraphicsCore* dxCommon) override;
        void Execute(const RenderContext& context, D3D12_GPU_DESCRIPTOR_HANDLE& outputSrvHandle) override;

        // ===== カメラ・ライティングリソース セッター =====

        /// @brief カメラ CBV アドレスを設定（スペキュラ計算用ビュー方向）
        void SetCameraCBVAddress(D3D12_GPU_VIRTUAL_ADDRESS address) { cameraCBVAddress_ = address; }

        /// @brief フォールバック用のカメラ位置を控える（有効なカメラがあるフレームだけ呼ぶ）
        /// @details カメラ不在フレーム（シーン構築中など）は cameraCBVAddress_ が 0 になる。
        ///          そのフレームでも gCamera へ必ず有効なアドレスを差せるよう、
        ///          直近の位置を控え、そのフレームの UploadRing に置いて差す。
        void UpdateFallbackCameraPosition(const Vector3& worldPosition) { fallbackCamera_.Set(CameraForGPU{ worldPosition }); }

        /// @brief ビューごとの定数を設定する（ビューを描く前に毎回呼ぶ）
        /// @param invViewProj 深度からワールド座標を戻す View*Projection の逆行列
        /// @param backgroundColor 物が映っていない画素に書く色（リニア）
        /// @details GPU へは Execute でそのフレームの UploadRing に置く。設定し直すたびに置き直すので、
        ///          1 フレームに複数のビューを描いても、それぞれのビューの値を読む。
        void SetViewParams(const Matrix4x4& invViewProj, const Vector4& backgroundColor)
        {
            deferredView_.Set(DeferredViewParams{ invViewProj, backgroundColor });
        }

        // ===== SSAO セッター =====

        /// @brief SSAO テクスチャ SRV を設定
        void SetSSAOHandle(D3D12_GPU_DESCRIPTOR_HANDLE handle) { ssaoHandle_ = handle; }

        /// @brief Water Caustics テクスチャ SRV を設定
        void SetWaterCausticsHandle(D3D12_GPU_DESCRIPTOR_HANDLE handle) { waterCausticsHandle_ = handle; }

        /// @brief Water Caustics デバッグ表示設定を設定
        void SetWaterCausticsDebugSettings(const WaterCausticsDebugSettings& settings) { waterCausticsDebug_.Set(settings); }

        /// @brief 水中ライティングの設定（このフレームで水中の点を照らすのに使った値）
        const WaterCausticsDebugSettings& GetWaterCausticsDebugSettings() const { return waterCausticsDebug_.Get(); }

        /// @brief 濡れ跡の定数を設定
        void SetWetSurfaceConstants(const WetSurfaceConstants& constants) { wetSurface_.Set(constants); }

        /// @brief 浜を上がった膜の濡れ跡のテクスチャ SRV を設定（無効時は {} を渡す）
        void SetSwashWetnessHandle(D3D12_GPU_DESCRIPTOR_HANDLE handle) { swashWetnessHandle_ = handle; }

        /// @brief 動く光の照り返し（DDGI）の値を設定（使わないフレームは既定の値を渡す）
        void SetDDGI(const DDGIBinding& ddgi) { ddgi_ = ddgi; }

        /// @brief レイで求めた物の映り込みの SRV を設定（撃っていないフレームは {} を渡す）
        void SetRTReflectionHandle(D3D12_GPU_DESCRIPTOR_HANDLE handle) { rtReflectionHandle_ = handle; }

        /// @brief 大量のライトの照明の拡散とつやの SRV を設定（照らしていないフレームは {} を渡す）
        void SetManyLightsHandles(D3D12_GPU_DESCRIPTOR_HANDLE diffuse, D3D12_GPU_DESCRIPTOR_HANDLE specular)
        {
            manyLightsDiffuseHandle_ = diffuse;
            manyLightsSpecularHandle_ = specular;
        }

        /// @brief RT シャドウマスク SRV を設定（DXR レイトレーシングシャドウ結果）
        /// @param handle  SRV ハンドル（無効時は {} を渡す）
        /// @param lightIndex  ディレクショナルライトのインデックス（0〜3）
        void SetRTShadowHandle(D3D12_GPU_DESCRIPTOR_HANDLE handle, uint32_t lightIndex = 0) {
            if (lightIndex < kMaxRTShadowLights) {
                rtShadowHandles_[lightIndex] = handle;
            }
        }

        /// @brief 局所ライトの影の枠を設定する
        /// @param localIndex 局所ライトの枠（0〜3）
        /// @param handle マスクの SRV（無効時は {}）
        /// @param key 枠に割り当てたライト（ライトの表の行の番号。無いときは kNoRTLocalShadowKey）
        void SetRTLocalShadow(uint32_t localIndex, D3D12_GPU_DESCRIPTOR_HANDLE handle, uint32_t key) {
            if (localIndex >= kMaxRTLocalShadowLights) {
                return;
            }
            localShadowHandles_[localIndex] = handle;
            uint32_t* keys[] = { &localShadowSlots_.key0, &localShadowSlots_.key1,
                &localShadowSlots_.key2, &localShadowSlots_.key3 };
            *keys[localIndex] = (handle.ptr != 0) ? key : kNoRTLocalShadowKey;
        }

        /// @brief 出力先レンダーターゲット名を設定
        void SetRenderTargetName(const std::string& name) { targetName_ = name; }

    protected:
        std::string GetTechniqueName() const override { return "DeferredLighting"; }
        const std::wstring& GetPixelShaderPath() const override;
        void OnConfigureRootSignature(RootSignatureConfig& config) override;

        /// @brief 常時有効な技術
        bool IsAlwaysEnabled() const override { return true; }

    private:
        /// @brief 宣言表（DeferredLightingBind::kDecls）を初期化時に 1 回だけ解決する
        /// @note 契約違反（必須リソースの不在・種別違い）はここで throw される
        void ResolveBindings();

        /// @brief 解決済みルートパラメータ表。描画中は添字でしか触らない
        BindingTable bindings_;

        // ===== 出力設定 =====
        std::string targetName_ = RenderTargetNames::SceneColor;

        // ===== ライティングリソース =====
        D3D12_GPU_VIRTUAL_ADDRESS cameraCBVAddress_ = 0;

        // カメラ不在フレーム用のフォールバック CBV。
        // 未設定のルート CBV は未定義の GPU 仮想アドレスを指すため、シェーダが gCamera を
        // 読んだ時点でページフォルト（＝デバイスロスト）になり得る。踏むかどうかは
        // ドライバ任せなので、環境によって落ちたり落ちなかったりする。
        // 中身の正しさより「常に有効なアドレスが差さっていること」が目的。
        PerFrameConstants<CameraForGPU> fallbackCamera_;

        /// @brief ビューごとの定数（HLSL 側 DeferredViewParams と一致させること）
        struct DeferredViewParams {
            Matrix4x4 invViewProj;    ///< 深度からワールド座標を戻す行列
            Vector4 backgroundColor;  ///< 物が映っていない画素の色（リニア）
        };

        static constexpr Cb::Field kDeferredViewParamsFields[] = {
            CB_FIELD(DeferredViewParams, invViewProj), CB_FIELD(DeferredViewParams, backgroundColor),
        };
        CB_VERIFY_LAYOUT(DeferredViewParams, kDeferredViewParamsFields);
        CB_BIND_HLSL(DeferredViewParams, kDeferredViewParamsFields, "gDeferredView");

        PerFrameConstants<DeferredViewParams> deferredView_;

        // ===== RT Shadow =====
        D3D12_GPU_DESCRIPTOR_HANDLE rtShadowHandles_[kMaxRTShadowLights]{};

        static constexpr Cb::Field kRTLocalShadowSlotsFields[] = {
            CB_FIELD(RTLocalShadowSlots, key0), CB_FIELD(RTLocalShadowSlots, key1),
            CB_FIELD(RTLocalShadowSlots, key2), CB_FIELD(RTLocalShadowSlots, key3),
        };
        CB_VERIFY_LAYOUT(RTLocalShadowSlots, kRTLocalShadowSlotsFields);
        CB_BIND_HLSL(RTLocalShadowSlots, kRTLocalShadowSlotsFields, "gRTLocalShadow");

        D3D12_GPU_DESCRIPTOR_HANDLE localShadowHandles_[kMaxRTLocalShadowLights]{};
        RTLocalShadowSlots localShadowSlots_{};

        // ===== SSAO =====
        D3D12_GPU_DESCRIPTOR_HANDLE ssaoHandle_{};

        // ===== Water Caustics =====
        D3D12_GPU_DESCRIPTOR_HANDLE waterCausticsHandle_{};
        PerFrameConstants<WaterCausticsDebugSettings> waterCausticsDebug_;

        // ===== 濡れ跡 =====
        static constexpr Cb::Field kWetSurfaceConstantsFields[] = {
            CB_FIELD(WetSurfaceConstants, enabled), CB_FIELD(WetSurfaceConstants, bottomHeight),
            CB_FIELD(WetSurfaceConstants, samplesPerMeter), CB_FIELD(WetSurfaceConstants, swashEnabled),
            CB_FIELD(WetSurfaceConstants, regionCenterXZ), CB_FIELD(WetSurfaceConstants, regionHalfExtentXZ),
            CB_FIELD(WetSurfaceConstants, swashOriginXZ), CB_FIELD(WetSurfaceConstants, swashTexelsPerMeter),
            CB_FIELD(WetSurfaceConstants, swashRestHeight), CB_FIELD(WetSurfaceConstants, wetness),
        };
        CB_VERIFY_LAYOUT(WetSurfaceConstants, kWetSurfaceConstantsFields);
        CB_BIND_HLSL(WetSurfaceConstants, kWetSurfaceConstantsFields, "gWetSurface");

        PerFrameConstants<WetSurfaceConstants> wetSurface_;
        D3D12_GPU_DESCRIPTOR_HANDLE swashWetnessHandle_{};

        // ===== 空アンビエント（大気散乱 SH。Sky Light 相当） =====
        // 有効フラグ・スケールは AtmosphereManager が持ち、Execute で毎フレーム UploadRing に置く
        static constexpr Cb::Field kSkyAmbientParamsFields[] = {
            CB_FIELD(SkyAmbientParams, enabled), CB_FIELD(SkyAmbientParams, scale),
            CB_FIELD(SkyAmbientParams, specularEnabled), CB_FIELD(SkyAmbientParams, padding),
        };
        CB_VERIFY_LAYOUT(SkyAmbientParams, kSkyAmbientParamsFields);
        CB_BIND_HLSL(SkyAmbientParams, kSkyAmbientParamsFields, "gSkyAmbient");

        // ===== 動く光の照り返し（DDGI） =====
        /// @brief 照り返しの表示の定数（HLSL 側 DDGILightingParams と一致させること）
        struct DDGILightingParams {
            uint32_t enabled = 0;
            uint32_t debugView = 0;
            float intensity = 1.0f;
            uint32_t padding0 = 0;
        };
        static constexpr Cb::Field kDDGILightingParamsFields[] = {
            CB_FIELD(DDGILightingParams, enabled), CB_FIELD(DDGILightingParams, debugView),
            CB_FIELD(DDGILightingParams, intensity), CB_FIELD(DDGILightingParams, padding0),
        };
        CB_VERIFY_LAYOUT(DDGILightingParams, kDDGILightingParamsFields);
        CB_BIND_HLSL(DDGILightingParams, kDDGILightingParamsFields, "gDDGILighting");

        DDGIBinding ddgi_{};

        // ===== 物の映り込み（レイトレーシング反射） =====
        D3D12_GPU_DESCRIPTOR_HANDLE rtReflectionHandle_{};

        // ===== 大量のライトの照明 =====
        D3D12_GPU_DESCRIPTOR_HANDLE manyLightsDiffuseHandle_{};
        D3D12_GPU_DESCRIPTOR_HANDLE manyLightsSpecularHandle_{};
    };
}
