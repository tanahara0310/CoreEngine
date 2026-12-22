#include "pch.h"
#include "Editor/Export/ShaderCooker.h"

#ifdef CORE_EDITOR

#include "EngineSystem/Settings/ProjectSettings.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Material/ShaderMaterial.h"
#include "Graphics/Material/ShaderMaterialPipeline.h"
#include "Graphics/Material/SurfaceMaterialPipeline.h"
#include "Graphics/Render/Particle/ParticleMaterialPipeline.h"
#include "Graphics/Shader/Cook/CookedShader.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Utility/Logger/Logger.h"

#include <cctype>
#include <format>
#include <fstream>
#include <memory>
#include <set>

namespace CoreEngine::Editor
{
    namespace
    {
        /// @brief Windows で扱えるパスの長さの上限（終端の文字を除く）
        constexpr size_t kMaxPathLength = 259;

        /// @brief 名前が .CS.hlsl で終わるか（大文字と小文字は区別しない）
        bool IsComputeShaderName(const std::string& path)
        {
            constexpr std::string_view kSuffix = ".cs.hlsl";
            if (path.size() < kSuffix.size()) {
                return false;
            }
            for (size_t index = 0; index < kSuffix.size(); ++index) {
                const char c = path[path.size() - kSuffix.size() + index];
                if (std::tolower(static_cast<unsigned char>(c)) != kSuffix[index]) {
                    return false;
                }
            }
            return true;
        }
    }

    std::vector<ShaderManifest::Entry> ShaderCooker::PlanTargets()
    {
        // 一度も描いていないマテリアルのシェーダも入れる（.mat が指すピクセルシェーダと頂点シェーダ。
        // プロジェクトのポストエフェクトのマテリアルと、名前が .CS.hlsl で終わるシェーダはコンピュートシェーダ。
        // 名前が .Surface.hlsl で終わるシェーダは 3D モデルの全部の入口と、描けないときのシェーダ。
        // 頂点の関数を持つものは頂点シェーダとレイトレの影の形を作るコンピュートシェーダも同じファイルから）
        const std::vector<ShaderManifest::Entry> recorded = ShaderManifest::GetInstance().Collect();
        std::set<ShaderManifest::Entry> targets(recorded.begin(), recorded.end());
        Logger& log = Logger::GetInstance();
        std::set<std::string> postEffectMaterials;
        for (const ProjectPostEffectSettings& effect : ProjectSettings::Get().GetPostEffects()) {
            const AssetInfo* const info = FindAssetInfo(effect.material, AssetType::Material);
            postEffectMaterials.insert(info ? ToAssetPath(*info) : effect.material);
        }
        const auto addSurfaceShader = [&targets, &log](const std::string& shaderPath) {
            const std::wstring file = log.Utf8ToPath(shaderPath).generic_wstring();
            const bool ownVertexShader = SurfaceShaderHasOwnVertexShader(shaderPath);
            for (const SurfaceMaterialStage& stage : kSurfaceMaterialStages) {
                targets.insert({ file, L"ps_6_0", stage.entryPoint });
                if (!ownVertexShader) {
                    targets.insert({ log.Utf8ToPath(stage.vertexShader).generic_wstring(), L"vs_6_0", L"main" });
                }
            }
            if (ownVertexShader) {
                targets.insert({ file, L"vs_6_0", kSurfaceStaticVertexEntry });
                targets.insert({ file, L"vs_6_0", kSurfaceSkinnedVertexEntry });
            }
            if (SurfaceShaderHasVertexFunction(shaderPath)) {
                targets.insert({ file, L"cs_6_0", kSurfaceDeformEntry });
            }
        };
        const auto addParticleShader = [&targets, &log](const std::string& shaderPath) {
            const std::wstring file = log.Utf8ToPath(shaderPath).generic_wstring();
            for (const wchar_t* entry : kParticleMaterialPixelEntries) {
                targets.insert({ file, L"ps_6_0", entry });
            }
            targets.insert({ log.Utf8ToPath(kParticleMaterialVertexShader).generic_wstring(), L"vs_6_0", L"main" });
        };
        // まわりの物を映す半透明の物の前方描画（使う場面を一度も描いていなくても入れる）
        targets.insert({ log.Utf8ToPath(kRayReflectionSurfaceShader).generic_wstring(),
            ToShaderProfile(SurfacePixelProfile::RayTracing), L"ForwardMain" });
        bool hasSurfaceMaterial = false;
        bool hasParticleMaterial = false;
        for (const AssetInfo* info : AssetDatabase::GetInstance().GetAssetsOfType(AssetType::Material)) {
            std::string shaderPath;
            std::string vertexShaderPath;
            if (info->fullPath.extension() != ".mat"
                || !ShaderMaterial::ReadShaderPaths(info->fullPath, shaderPath, vertexShaderPath)
                || shaderPath.empty()) {
                continue;
            }
            if (postEffectMaterials.contains(ToAssetPath(*info)) || IsComputeShaderName(shaderPath)) {
                targets.insert({ log.Utf8ToPath(shaderPath).generic_wstring(), L"cs_6_0", L"main" });
                continue;
            }
            if (IsSurfaceShaderPath(shaderPath)) {
                addSurfaceShader(shaderPath);
                hasSurfaceMaterial = true;
                continue;
            }
            if (IsParticleShaderPath(shaderPath)) {
                addParticleShader(shaderPath);
                hasParticleMaterial = true;
                continue;
            }
            if (vertexShaderPath.empty()) {
                vertexShaderPath = kStandardMaterialVertexShader;
            }
            targets.insert({ log.Utf8ToPath(shaderPath).generic_wstring(), L"ps_6_0", L"main" });
            targets.insert({ log.Utf8ToPath(vertexShaderPath).generic_wstring(), L"vs_6_0", L"main" });
        }
        if (hasSurfaceMaterial) {
            addSurfaceShader(kErrorSurfaceShader);
        }
        if (hasParticleMaterial) {
            addParticleShader(kErrorParticleShader);
        }
        return std::vector<ShaderManifest::Entry>(targets.begin(), targets.end());
    }

    std::string ShaderCooker::Cook(const ShaderManifest::Entry& target, const std::filesystem::path& destination,
        int& writtenFiles, std::uintmax_t& writtenBytes)
    {
        Logger& log = Logger::GetInstance();
        const std::filesystem::path cookedRelative =
            CookedShader::ToCookedPath(std::filesystem::path(target.filePath), target.profile, target.entryPoint);
        if (cookedRelative.empty()) {
            log.Logf(LogLevel::WARNING, LogCategory::Shader, "{}",
                "アセットのフォルダの外にあるシェーダは書き出しません: " + log.WideToUtf8(target.filePath));
            return {};
        }
        const std::filesystem::path cooked = destination / cookedRelative;
        if (cooked.native().size() > kMaxPathLength) {
            return std::format("{} は {} 文字あり、Windows のパスの上限（{} 文字）を超えるので書けません。"
                "プロジェクトをもっと短いパスの場所へ移してください",
                log.PathToUtf8(cooked), cooked.native().size(), kMaxPathLength);
        }

        // IDxcCompiler3 はスレッドをまたいで使えないので、呼んだスレッドごとに 1 つ持つ
        thread_local std::unique_ptr<ShaderCompiler> compiler;
        if (!compiler) {
            compiler = std::make_unique<ShaderCompiler>();
            compiler->Initialize();
        }

        std::string error;
        const Microsoft::WRL::ComPtr<IDxcBlob> blob =
            compiler->CompileForCooking(target.filePath, target.profile, target.entryPoint, error);
        if (!blob) {
            return error;
        }

        std::error_code ec;
        std::filesystem::create_directories(cooked.parent_path(), ec);
        if (ec) {
            return log.PathToUtf8(cooked.parent_path()) + " を作れませんでした";
        }
        std::ofstream file(cooked, std::ios::binary | std::ios::trunc);
        file.write(static_cast<const char*>(blob->GetBufferPointer()), static_cast<std::streamsize>(blob->GetBufferSize()));
        if (!file) {
            return log.PathToUtf8(cooked) + " を書けませんでした";
        }

        writtenBytes += blob->GetBufferSize();
        ++writtenFiles;
        return {};
    }
}

#endif // CORE_EDITOR
