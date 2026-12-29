#include "pch.h"
#include "Graphics/Water/WaterCVars.h"
#include "WaterSurfaceComponent.h"

#include "GameObject/GameObject.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Pipeline/CustomShaderPipeline.h"
#include "Graphics/Upscaling/Upscaling.h"
#include "Graphics/Water/Surface/WaterShaderResourceBinder.h"
#include "Graphics/Water/Surface/WaterSurfaceMeshGenerator.h"
#include "EngineSystem/EngineSystem.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Reflection/PropertySerializer.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include <filesystem>

REFLECT_REGISTER(CoreEngine::WaterSurfaceComponent)
COMPONENT_REGISTER(CoreEngine::WaterSurfaceComponent)

namespace CoreEngine
{
    namespace
    {
        /// @brief 水面 1 枚ごとの値の保存キー（プロファイルには入れない）
        constexpr const char* kSurfaceOnlyKeys[] = { "size", "resolution", "primary", "tideAmplitude", "profileAsset" };

        /// @brief プロファイルの保存形の版を書くキー
        constexpr const char* kProfileVersionKey = "version";

        /// @brief 保存形から水面 1 枚ごとの値と版を取り除く
        void EraseNonProfileKeys(json& parameters)
        {
            for (const char* const key : kSurfaceOnlyKeys) {
                parameters.erase(key);
            }
            parameters.erase(kProfileVersionKey);
        }
    }

    bool WaterSurfaceComponent::WritesMotionVector() const
    {
        return WaterCVars::WriteMotionVector.Get();
    }

    WaterSurfaceComponent::WaterSurfaceComponent(float size, uint32_t resolution)
        : size_(size)
        , resolution_(resolution) {
        waterCB_.activeWaveCount = kMaxWaterWaveCount;
        frameCB_.useFFTOceanNormalMap = waveModel_ == WaterWaveModelType::FFTOcean ? 1 : 0;

        // デフォルトの波パラメータを設定（16 本の Gerstner Wave を重ね合わせる）
        waterCB_.waves[0]  = { {  1.0f,  0.0f }, 0.18f, 14.0f, 1.6f, 0.24f, 0.0f };
        waterCB_.waves[1]  = { {  0.7f,  0.7f }, 0.10f, 10.0f, 2.0f, 0.16f, 1.4f };
        waterCB_.waves[2]  = { { -0.5f,  0.8f }, 0.06f,  7.0f, 2.3f, 0.10f, 2.7f };
        waterCB_.waves[3]  = { {  0.2f, -0.9f }, 0.03f,  5.0f, 2.7f, 0.06f, 4.1f };
        waterCB_.waves[4]  = { {  0.9f,  0.3f }, 0.028f, 16.0f, 1.3f, 0.05f, 0.7f };
        waterCB_.waves[5]  = { {  0.3f,  0.9f }, 0.024f, 12.0f, 1.5f, 0.05f, 1.6f };
        waterCB_.waves[6]  = { { -0.8f,  0.2f }, 0.021f, 10.0f, 1.8f, 0.04f, 2.5f };
        waterCB_.waves[7]  = { { -0.6f, -0.5f }, 0.018f,  8.5f, 2.0f, 0.04f, 3.4f };
        waterCB_.waves[8]  = { {  0.4f, -0.9f }, 0.016f,  7.5f, 2.2f, 0.03f, 4.2f };
        waterCB_.waves[9]  = { {  1.0f, -0.1f }, 0.014f, 15.0f, 1.2f, 0.03f, 0.9f };
        waterCB_.waves[10] = { {  0.1f,  1.0f }, 0.013f, 13.0f, 1.4f, 0.03f, 1.9f };
        waterCB_.waves[11] = { { -0.9f,  0.4f }, 0.012f, 11.0f, 1.7f, 0.02f, 2.8f };
        waterCB_.waves[12] = { { -0.2f, -1.0f }, 0.011f,  9.0f, 2.0f, 0.02f, 3.7f };
        waterCB_.waves[13] = { {  0.8f, -0.6f }, 0.010f,  7.0f, 2.2f, 0.02f, 4.6f };
        waterCB_.waves[14] = { {  0.6f,  0.8f }, 0.009f,  6.0f, 2.4f, 0.02f, 5.3f };
        waterCB_.waves[15] = { { -0.7f,  0.6f }, 0.008f,  5.5f, 2.6f, 0.01f, 6.0f };
    }

    bool WaterSurfaceComponent::RequiresComponent(const IComponent& other) const {
        return &other == static_cast<const IComponent*>(transformComponent_)
            || &other == static_cast<const IComponent*>(meshRenderer_);
    }

    void WaterSurfaceComponent::Awake() {
        GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        transformComponent_ = owner->GetOrAddComponent<TransformComponent>();
        meshRenderer_ = owner->GetOrAddComponent<MeshRendererComponent>();

        // 保存した値を読んだ後なので、プロファイルの値で上書きしてから波のモデルを決める
        LoadProfileFromAsset();
        waveModel_ = profile_.WaveModel();
        frameCB_.useFFTOceanNormalMap = waveModel_ == WaterWaveModelType::FFTOcean ? 1 : 0;

        // 水面は専用のパスで描く（GameObject の描画項目はパスから種別を決める）
        meshRenderer_->SetRenderPassType(RenderPassType::WaterSurface);
        meshRenderer_->SetPrimitive(CreateMeshGenerator());

        // 独自シェーダーを使用するよう登録する
        meshRenderer_->SetCustomShaderProvider(this);

        // 水面は半透明オブジェクトとして描画する
        meshRenderer_->SetBlendMode(BlendMode::kBlendModeNormal);

        // 定数の置き場所をつなぐ
        auto* dxCommon = FindService<GraphicsCore>(*this);
        if (dxCommon) {
            constantBuffers_.Initialize(dxCommon->GetUploadRing());
            UploadWaterConstants();
            constantBuffers_.UpdateFrameConstants(frameCB_);
        }

        // 登録したシェーダーを含めてメッシュを作る
        meshRenderer_->ReloadFromSpec();
    }

    void WaterSurfaceComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property) {
        if (property.type == Reflection::PropertyType::AssetRef) {
            LoadProfileFromAsset();
        }
    }

    void WaterSurfaceComponent::SetProfileAsset(std::string_view pathOrName) {
        profileAsset_.SetPath(pathOrName);
        LoadProfileFromAsset();
    }

    bool WaterSurfaceComponent::LoadProfileFromAsset() {
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        const json document = ReadProfileAsset();
        if (!descriptor || !document.is_object()) {
            return false;
        }
        Reflection::PropertySerializer::Load(*descriptor, this, document);
        return true;
    }

    json WaterSurfaceComponent::ReadProfileAsset() const {
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        if (!profileAsset_.IsSet() || !descriptor) {
            return json();
        }

        const std::string path = profileAsset_.GetPath();
        json document = JsonManager::GetInstance().LoadJson(path);
        if (!document.is_object()) {
            Logger::GetInstance().Warnf(LogCategory::System,
                "WaterSurface: プロファイルを読めません: {}", path);
            return json();
        }

        // 古い版で書いたプロファイルは、コンポーネントの保存値と同じ移行を通す
        const auto version = document.find(kProfileVersionKey);
        const uint32_t savedVersion = Reflection::PropertySerializer::ReadVersion(
            version != document.end() ? *version : json());
        if (savedVersion != descriptor->version) {
            Reflection::PropertySerializer::MigrateParameters(*descriptor, savedVersion, document);
        }
        EraseNonProfileKeys(document);
        return document;
    }

    json WaterSurfaceComponent::BuildProfileJson() const {
        json document = json::object();
        const Reflection::TypeDescriptor* const descriptor = GetTypeDescriptor();
        if (!descriptor) {
            return document;
        }
        Reflection::PropertySerializer::Save(*descriptor, this, document);
        EraseNonProfileKeys(document);
        document[kProfileVersionKey] = descriptor->version;
        return document;
    }

    bool WaterSurfaceComponent::SaveProfileToAsset() const {
        return profileAsset_.IsSet() && WriteProfile(profileAsset_.GetPath());
    }

    bool WaterSurfaceComponent::WriteProfile(const std::string& assetPath) const {
        return JsonManager::GetInstance().SaveJson(assetPath, BuildProfileJson());
    }

    std::wstring WaterSurfaceComponent::GetVertexShaderPath() const {
        return waveModel_ == WaterWaveModelType::FFTOcean
            ? L"FFTWater.VS.hlsl"
            : L"Water.VS.hlsl";
    }

    std::wstring WaterSurfaceComponent::GetPixelShaderPath() const {
        return L"Water.PS.hlsl";
    }

    void WaterSurfaceComponent::RebuildWaterShaderPipeline() {
        auto* dxCommon = FindService<GraphicsCore>(*this);
        auto* modelManager = FindService<ModelManager>(*this);
        if (!dxCommon || !modelManager) {
            return;
        }

        // 旧カスタムPSOがGPU実行中のまま破棄されると
        // OBJECT_DELETED_WHILE_STILL_IN_USE が発生するため、切替時のみ同期する。
        Logger::GetInstance().Infof(
            LogCategory::Graphics,
            LogSubCategory::Pipeline,
            "WaterPlane: begin shader pipeline rebuild. wait for GPU before PSO replacement. waveModel={}",
            static_cast<uint32_t>(waveModel_));
        dxCommon->WaitForGpuIdle();

        meshRenderer_->SetCustomShaderProvider(this);
        meshRenderer_->RebuildCustomShaderPipeline();

        Logger::GetInstance().Infof(
            LogCategory::Graphics,
            LogSubCategory::Pipeline,
            "WaterPlane: end shader pipeline rebuild. waveModel={}",
            static_cast<uint32_t>(waveModel_));
    }

    void WaterSurfaceComponent::BindCustomResources(
        ID3D12GraphicsCommandList* cmdList,
        const CustomShaderPipeline* pipeline) const {

        const D3D12_GPU_VIRTUAL_ADDRESS waterCBGpuAddress = constantBuffers_.GetWaterCBGpuAddress();
        if (!cmdList || !pipeline || waterCBGpuAddress == 0) {
            return;
        }

        // Water 専用のバインダへ委譲して CBV / SRV の接続を行う
        // （バインダは宣言表の解決結果をキャッシュするので mutable。
        //   BindCustomResources は ICustomShaderProvider の const 契約に縛られている）
        shaderResourceBinder_.Bind(
            cmdList,
            pipeline,
            waterCBGpuAddress,
            constantBuffers_.GetFrameCBGpuAddress(),
            renderResources_);
    }

    void WaterSurfaceComponent::ApplyFrameBinding(const WaterFrameBinding& binding) {
        renderResources_ = binding.resources;

        // ---- SRV / リソースの実在から、シェーダー側の参照フラグを 1 箇所で導出する ----
        // 以前は 5 個の setter がそれぞれ「自分の担当フラグ」を立てており、
        // 「SRV は繋がっているのにフラグが前フレームのまま」という食い違いが起きうる形だった。
        frameCB_.reflectionEnabled = renderResources_.HasReflectionTexture() ? 1 : 0;
        frameCB_.rtRefractionEnabled = renderResources_.HasRefractionColor() ? 1 : 0;
        frameCB_.aerialPerspectiveEnabled =
            (binding.aerialPerspectiveEnabled && renderResources_.HasAtmosphere()) ? 1 : 0;
        frameCB_.skyAmbientEnabled =
            (binding.skyAmbientEnabled && renderResources_.skyIrradianceSRV.ptr != 0) ? 1 : 0;
        frameCB_.skyEnvReflectionEnabled =
            (binding.skyEnvReflectionEnabled && renderResources_.skyEnvironmentSRV.ptr != 0) ? 1 : 0;
        frameCB_.sunVisibilityEnabled = renderResources_.HasSunVisibility() ? 1 : 0;
        frameCB_.seabedEnabled = (renderResources_.HasSeabedHeight() && binding.seabedSize > 0.0f) ? 1 : 0;
        frameCB_.seabedOriginXZ[0] = binding.seabedOriginXZ[0];
        frameCB_.seabedOriginXZ[1] = binding.seabedOriginXZ[1];
        frameCB_.seabedInvSize = (binding.seabedSize > 0.0f) ? 1.0f / binding.seabedSize : 0.0f;
        frameCB_.shoreFoamEnabled = (frameCB_.seabedEnabled != 0 && renderResources_.HasShoreFoam()) ? 1 : 0;

        // 粗い格子のワールドの範囲（回転は扱わない）と、岸の細かい格子
        const Vector2 cellSize = GetMeshCellSizeXZ();
        const Vector2 meshOrigin = GetMeshOriginXZ();
        const Vector2 meshSize = GetMeshSizeXZ();
        frameCB_.meshCellSizeXZ[0] = cellSize.x;
        frameCB_.meshCellSizeXZ[1] = cellSize.y;
        frameCB_.meshGridOriginXZ[0] = meshOrigin.x;
        frameCB_.meshGridOriginXZ[1] = meshOrigin.y;
        frameCB_.meshGridSizeXZ[0] = meshSize.x;
        frameCB_.meshGridSizeXZ[1] = meshSize.y;
        frameCB_.shoreMeshEnabled = (binding.shoreMeshEnabled && frameCB_.seabedEnabled != 0) ? 1 : 0;
        frameCB_.shoreMeshBlendWidth = (std::max)(frameCB_.meshCellSizeXZ[0], frameCB_.meshCellSizeXZ[1]);
        frameCB_.shoreMeshCellSize = binding.seabedSize / static_cast<float>(WaterSurfaceMeshGenerator::kShoreSubdivisions);
        frameCB_.tideHeight = GetTideHeight();
        frameCB_.shoreRunupHeight = (frameCB_.shoreMeshEnabled != 0) ? binding.shoreRunupHeight : 0.0f;
        frameCB_.shoreRunupTime = binding.shoreRunupTime;

        // 岸の格子の外を囲む輪
        frameCB_.meshRingCount = (frameCB_.shoreMeshEnabled != 0 && renderResources_.HasRingMeshDisplacement())
            ? (std::min)(binding.meshRingCount, WaterSurfaceMeshGenerator::kMaxRingCount) : 0u;
        for (int i = 0; i < 2; ++i) {
            frameCB_.meshRingOriginsXZ01[i] = binding.meshRingOriginsXZ[0][i];
            frameCB_.meshRingOriginsXZ01[2 + i] = binding.meshRingOriginsXZ[1][i];
            frameCB_.meshRingOriginsXZ23[i] = binding.meshRingOriginsXZ[2][i];
            frameCB_.meshRingOriginsXZ23[2 + i] = binding.meshRingOriginsXZ[3][i];
        }

        // 海の範囲マップ
        const WaterSeaMapBinding& seaMap = binding.seaMap;
        frameCB_.seaMapEnabled = (renderResources_.HasSeaMap() && seaMap.resolution[0] > 0 && seaMap.resolution[1] > 0) ? 1 : 0;
        for (int c = 0; c < 2; ++c) {
            frameCB_.seaMapOriginXZ[c] = seaMap.originXZ[c];
            frameCB_.seaMapResolution[c] = seaMap.resolution[c];
        }
        frameCB_.seaMapTexelsPerMeter = seaMap.texelsPerMeter;
        frameCB_.seaMapDepthOffset = seaMap.depthOffset;
        frameCB_.pixelFootprintScale = Upscaling::GetPixelFootprintScale();
        for (int c = 0; c < 3; ++c) {
            frameCB_.seaMapCascadeWaveHeights[c] = seaMap.cascadeWaveHeights[c];
        }
        frameCB_.shoreWaveHeight = (frameCB_.seaMapEnabled != 0) ? binding.shoreWaveHeight : 0.0f;

        // 水の波紋
        const WaterRippleBinding& ripple = binding.ripple;
        frameCB_.rippleStrength = profile_.rippleStrength;
        frameCB_.rippleEnabled =
            (renderResources_.HasRipple() && ripple.enabled != 0 && profile_.rippleStrength > 0.0f) ? 1 : 0;
        frameCB_.rippleOriginsXZ01[0] = ripple.originsXZ[0][0];
        frameCB_.rippleOriginsXZ01[1] = ripple.originsXZ[0][1];
        frameCB_.rippleOriginsXZ01[2] = ripple.originsXZ[1][0];
        frameCB_.rippleOriginsXZ01[3] = ripple.originsXZ[1][1];
        frameCB_.rippleOrigin2XZ[0] = ripple.originsXZ[2][0];
        frameCB_.rippleOrigin2XZ[1] = ripple.originsXZ[2][1];
        for (int c = 0; c < 3; ++c) {
            frameCB_.rippleInvSizes[c] = ripple.invSizes[c];
        }

        // 物がかき回した所の泡（どの水面も、泡を出す水面なら同じ格子を読む）
        const WaterObjectFoamBinding& objectFoam = binding.objectFoam;
        frameCB_.objectFoamEnabled =
            (renderResources_.HasObjectFoam() && objectFoam.enabled != 0 && profile_.foamEnabled) ? 1 : 0;
        frameCB_.foamPatternMode = renderResources_.HasFoamPattern() ? 1 : 0;
        for (int c = 0; c < 2; ++c) {
            frameCB_.objectFoamOriginXZ[c] = objectFoam.originXZ[c];
            frameCB_.objectFoamDriftOffsetXZ[c] = objectFoam.driftOffsetXZ[c];
        }
        frameCB_.objectFoamInvSize = objectFoam.invSize;
        frameCB_.objectFoamFlowTime = objectFoam.flowTime;

        frameCB_.skyAmbientScale = binding.skyAmbientScale;
        frameCB_.fineWaveMeanSquareSlope = binding.fineWaveMeanSquareSlope;

        // 不正なクリップ距離（0 や逆転）はシェーダーの LinearizeDepth を破綻させるため、
        // 直前の有効値を維持する
        if (binding.cameraNearZ > 0.0f && binding.cameraFarZ > binding.cameraNearZ) {
            frameCB_.cameraNearZ = binding.cameraNearZ;
            frameCB_.cameraFarZ = binding.cameraFarZ;
        }

        UploadFrameConstants();
    }

    void WaterSurfaceComponent::UploadFrameConstants() {
        constantBuffers_.UpdateFrameConstants(frameCB_);
    }

    void WaterSurfaceComponent::UploadWaterConstants() {
        drawnWaterCB_ = waterCB_;
        for (WaveParams& wave : drawnWaterCB_.waves) {
            wave.amplitude *= profile_.amplitudeScale;
        }
        constantBuffers_.UpdateWaterConstants(drawnWaterCB_);
    }

    void WaterSurfaceComponent::SetWaveModel(WaterWaveModelType waveModel) {
        if (waveModel_ == waveModel) {
            return;
        }

        waveModel_ = waveModel;
        frameCB_.useFFTOceanNormalMap = waveModel_ == WaterWaveModelType::FFTOcean ? 1 : 0;
        RebuildWaterShaderPipeline();
        UploadFrameConstants();

        Logger::GetInstance().Infof(
            LogCategory::Graphics,
            LogSubCategory::Pipeline,
            "WaterPlane: switched water shader path. waveModel={} hasFFTSRVs={} vertexShader={} pixelShader={}",
            static_cast<uint32_t>(waveModel_),
            HasFFTOceanTextureSRVs(),
            std::filesystem::path(GetVertexShaderPath()).string(),
            std::filesystem::path(GetPixelShaderPath()).string());
    }

    float WaterSurfaceComponent::GetWaterLevel() const {
        const float baseHeight = transformComponent_ ? GetTransform().GetTranslate().y : 0.0f;
        return baseHeight + GetTideHeight();
    }

    Vector2 WaterSurfaceComponent::GetMeshCellSizeXZ() const {
        if (!transformComponent_) {
            return { 0.0f, 0.0f };
        }
        const Vector3 scale = GetTransform().GetScale();
        const float cells = static_cast<float>((std::max)(resolution_, 1u));
        return { size_ * scale.x / cells, size_ * scale.z / cells };
    }

    Vector2 WaterSurfaceComponent::GetMeshOriginXZ() const {
        if (!transformComponent_) {
            return { 0.0f, 0.0f };
        }
        const WorldTransform& transform = GetTransform();
        const Vector3 translate = transform.GetTranslate();
        const Vector3 scale = transform.GetScale();
        return { translate.x - 0.5f * size_ * scale.x, translate.z - 0.5f * size_ * scale.z };
    }

    Vector2 WaterSurfaceComponent::GetMeshSizeXZ() const {
        if (!transformComponent_) {
            return { 0.0f, 0.0f };
        }
        const Vector3 scale = GetTransform().GetScale();
        return { size_ * scale.x, size_ * scale.z };
    }

    void WaterSurfaceComponent::SetTideHeight(float height) {
        tideOverridden_ = true;
        tideOverrideHeight_ = height;
    }

    void WaterSurfaceComponent::ClearTideHeight() {
        tideOverridden_ = false;
    }

    void WaterSurfaceComponent::SetWave(uint32_t index, const WaveParams& wave) {
        if (index < kMaxWaterWaveCount) {
            waterCB_.waves[index] = wave;
        }
    }

    void WaterSurfaceComponent::SetActiveWaveCount(uint32_t count) {
        waterCB_.activeWaveCount = (count > kMaxWaterWaveCount) ? kMaxWaterWaveCount : count;
    }

    void WaterSurfaceComponent::SetFresnelParameters(float reflectanceScale, float baseReflectance) {
        frameCB_.fresnelReflectanceScale = reflectanceScale;
        frameCB_.fresnelBaseReflectance = baseReflectance;
    }

    void WaterSurfaceComponent::SetDepthFade(bool enabled) {
        frameCB_.depthFadeEnabled = enabled ? 1 : 0;
    }

    void WaterSurfaceComponent::SetDepthFadeDebug(bool enabled, float debugScale) {
        frameCB_.depthFadeDebugEnabled = enabled ? 1 : 0;
        frameCB_.depthFadeDebugScale = debugScale;
        Logger::GetInstance().Infof(
            LogCategory::Graphics,
            LogSubCategory::Pipeline,
            "WaterPlane depth fade debug changed: enabled={} debugScale={:.3f}",
            frameCB_.depthFadeDebugEnabled,
            frameCB_.depthFadeDebugScale);
    }

    void WaterSurfaceComponent::SetDepthDebugViewMode(WaterDebugViewMode mode) {
        frameCB_.depthDebugViewMode = static_cast<uint32_t>(mode);
        Logger::GetInstance().Infof(
            LogCategory::Graphics,
            LogSubCategory::Pipeline,
            "WaterPlane debug view mode changed: mode={} debugEnabled={} debugScale={:.3f}",
            frameCB_.depthDebugViewMode,
            frameCB_.depthFadeDebugEnabled,
            frameCB_.depthFadeDebugScale);
    }

    void WaterSurfaceComponent::SetFoamParameters(
        bool enabled, float bias, float gain, float opacity,
        const Vector3& cascadeWeights, float decaySeconds) {
        frameCB_.foamEnabled = enabled ? 1 : 0;
        frameCB_.foamBias = bias;
        frameCB_.foamGain = gain;
        frameCB_.foamOpacity = opacity;
        frameCB_.foamCascadeWeights[0] = cascadeWeights.x;
        frameCB_.foamCascadeWeights[1] = cascadeWeights.y;
        frameCB_.foamCascadeWeights[2] = cascadeWeights.z;
        frameCB_.foamDecaySeconds = decaySeconds;
    }

    void WaterSurfaceComponent::SetWaveGroupPhase(const std::array<float, 3>& phase) {
        for (size_t i = 0; i < phase.size(); ++i) {
            frameCB_.waveGroupPhase[i] = phase[i];
        }
    }

    void WaterSurfaceComponent::SetFoamMotion(
        const std::array<float, 2>& driftOffsetXZ, const std::array<float, 2>& stretchAxis, float patternTime) {
        for (size_t i = 0; i < 2; ++i) {
            frameCB_.foamDriftOffsetXZ[i] = driftOffsetXZ[i];
            frameCB_.foamStretchAxis[i] = stretchAxis[i];
        }
        frameCB_.foamPatternTime = patternTime;
    }

    void WaterSurfaceComponent::SetFoamResidue(
        const std::array<float, 4>& originsXZ, const std::array<float, 2>& invSizes, float meanCoverage) {
        for (size_t i = 0; i < originsXZ.size(); ++i) {
            frameCB_.foamResidueOriginsXZ[i] = originsXZ[i];
        }
        for (size_t i = 0; i < invSizes.size(); ++i) {
            frameCB_.foamResidueInvSizes[i] = invSizes[i];
        }
        frameCB_.foamResidueMeanCoverage = meanCoverage;
    }

    void WaterSurfaceComponent::SetWaterOpticalCoefficients(const Vector3& absorptionCoeff, const Vector3& scatteringCoeff) {
        frameCB_.absorptionCoeff[0] = absorptionCoeff.x;
        frameCB_.absorptionCoeff[1] = absorptionCoeff.y;
        frameCB_.absorptionCoeff[2] = absorptionCoeff.z;
        frameCB_.scatteringCoeff[0] = scatteringCoeff.x;
        frameCB_.scatteringCoeff[1] = scatteringCoeff.y;
        frameCB_.scatteringCoeff[2] = scatteringCoeff.z;
    }

    void WaterSurfaceComponent::SetRefractiveIndex(float refractiveIndex) {
        frameCB_.refractiveIndex = refractiveIndex;
    }

    void WaterSurfaceComponent::SetBaseColor(const Vector4& color) {
        auto* mat = GetModel() ? GetModel()->GetMaterial() : nullptr;
        if (mat) { mat->SetColor(color); }
    }

    void WaterSurfaceComponent::SetRoughness(float roughness) {
        auto* mat = GetModel() ? GetModel()->GetMaterial() : nullptr;
        if (mat) { mat->SetRoughness(roughness); }
    }

    void WaterSurfaceComponent::SetSimulationTime(float timeSeconds) {
        // simulation 層が決定した時間を CPU / GPU の WaterConstants へ反映する
        elapsedTime_ = timeSeconds;
        waterCB_.time = timeSeconds;
        UploadWaterConstants();
    }

    std::unique_ptr<IPrimitiveMeshGenerator> WaterSurfaceComponent::CreateMeshGenerator() const {
        return std::make_unique<WaterSurfaceMeshGenerator>(size_, resolution_, WaterSurfaceMeshGenerator::kMaxRingCount);
    }
}
