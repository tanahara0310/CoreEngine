#include "pch.h"
#include "MeshImporter.h"
#include "Graphics/Model/Animation/AnimationLoader.h"
#include "Graphics/Model/Import/CmeshFile.h"
#include "Graphics/Model/ModelLoader.h"
#include "Graphics/Model/VertexData.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include "externals/meshoptimizer/src/meshoptimizer.h"

#include <algorithm>
#include <format>
#include <limits>
#include <unordered_map>

namespace CoreEngine
{
    namespace
    {
        // LOD を作るのはハイポリのモデルだけ（小さいモデルは簡略化の効果が無く、生成とバッファの増加だけが残る）
        constexpr size_t kMinTriangleCountForLod = 10000;   // モデル全体でこれ未満なら LOD を作らない
        constexpr size_t kMinSubMeshIndexCount = 3 * 256;   // サブメッシュ単位の下限（小物は原型のまま）
        constexpr size_t kMinSubMeshIndexCountOn = 3 * 32;  // 「作る」のときのサブメッシュ単位の下限
        constexpr float kLodRatios[] = { 0.25f, 0.06f };    // LOD1 / LOD2 の目標三角形比率
        constexpr float kLodTargetError = 0.05f;            // 許容誤差（AABB 対角に対する相対値）
        // 「作る」のときの LOD1 / LOD2 の許容誤差（モデル全体の大きさに対する割合）
        constexpr float kLodKeepShapeErrors[] = { 0.025f, 0.05f };
        // Sloppy への切り替えは目標三角形数への到達を優先するので、誤差の上限を実質無効にする
        constexpr float kLodSloppyTargetError = std::numeric_limits<float>::max();
        constexpr float kOverdrawThreshold = 1.05f;         // ACMR を最大 5% 悪化させてよい範囲でオーバードローを減らす

        /// @brief テクスチャのパスを綴り（Application/… か Engine/…）にする（根の外ならそのまま）
        std::string ToSpelled(const std::string& path)
        {
            if (path.empty()) {
                return path;
            }
            const std::filesystem::path relative = ProjectPaths::MakeRelative(Logger::GetInstance().Utf8ToPath(path));
            if (relative.empty()) {
                return path;
            }
            std::string spelled = Logger::GetInstance().PathToUtf8(relative);
            std::replace(spelled.begin(), spelled.end(), '\\', '/');
            return spelled;
        }

        Vector3 PositionOf(const VertexData& vertex)
        {
            return { vertex.position.x, vertex.position.y, vertex.position.z };
        }

        /// @brief 三角形の面の向き（巻き順から求めた外積を、頂点の法線の向きにそろえる符号を掛けたもの）
        Vector3 FaceNormal(const std::vector<VertexData>& vertices, const unsigned int* triangle, float orientation)
        {
            const Vector3 a = PositionOf(vertices[triangle[0]]);
            const Vector3 b = PositionOf(vertices[triangle[1]]);
            const Vector3 c = PositionOf(vertices[triangle[2]]);
            return Cross(b - a, c - a) * orientation;
        }

        /// @brief 法線の継ぎ目をまたいで簡略化し、各角を同じ位置にある元の頂点のうち面の向きがいちばん近いものへ選び直す
        /// @param absoluteError 許す誤差（モデルの座標の長さ）
        /// @param resultError 出た誤差（モデルの座標の長さ）
        /// @note 面ごとに法線を持つモデル（頂点を共有しない三角形の集まり）に使う
        size_t SimplifyAcrossSeams(std::vector<unsigned int>& destination, const unsigned int* source, size_t indexCount,
                                   const std::vector<VertexData>& vertices, size_t targetIndexCount, float absoluteError,
                                   float* resultError)
        {
            const size_t vertexCount = vertices.size();
            const size_t count = meshopt_simplify(
                destination.data(), source, indexCount, &vertices[0].position.x, vertexCount, sizeof(VertexData),
                targetIndexCount, absoluteError, meshopt_SimplifyPermissive | meshopt_SimplifyErrorAbsolute, resultError);

            // 巻き順の外積を頂点の法線の向きにそろえる符号を、元の三角形から決める
            float agreement = 0.0f;
            for (size_t i = 0; i + 2 < indexCount; i += 3) {
                const Vector3 normal = FaceNormal(vertices, source + i, 1.0f);
                agreement += Dot(normal, vertices[source[i]].normal + vertices[source[i + 1]].normal + vertices[source[i + 2]].normal);
            }
            const float orientation = agreement < 0.0f ? -1.0f : 1.0f;

            // 同じ位置ごとに、そこにある元の頂点（この部品の頂点だけ）
            std::vector<unsigned int> shadow(indexCount);
            meshopt_generateShadowIndexBuffer(
                shadow.data(), source, indexCount, &vertices[0].position.x, vertexCount, sizeof(float) * 3, sizeof(VertexData));
            std::unordered_map<unsigned int, unsigned int> samePositionOf;
            std::unordered_map<unsigned int, std::vector<unsigned int>> corners;
            for (size_t i = 0; i < indexCount; ++i) {
                samePositionOf[source[i]] = shadow[i];
                std::vector<unsigned int>& list = corners[shadow[i]];
                if (std::find(list.begin(), list.end(), source[i]) == list.end()) {
                    list.push_back(source[i]);
                }
            }

            for (size_t t = 0; t + 2 < count; t += 3) {
                const Vector3 normal = Normalize(FaceNormal(vertices, destination.data() + t, orientation));
                for (size_t k = 0; k < 3; ++k) {
                    const std::vector<unsigned int>& list = corners[samePositionOf[destination[t + k]]];
                    unsigned int best = list.front();
                    float bestDot = -std::numeric_limits<float>::max();
                    for (const unsigned int candidate : list) {
                        const float d = Dot(vertices[candidate].normal, normal);
                        if (d > bestDot) {
                            bestDot = d;
                            best = candidate;
                        }
                    }
                    destination[t + k] = best;
                }
            }
            return count;
        }
    }

    MeshLodMode MeshImporter::ParseLodMode(std::string_view value)
    {
        if (value == "on") {
            return MeshLodMode::On;
        }
        if (value == "off") {
            return MeshLodMode::Off;
        }
        return MeshLodMode::Auto;
    }

    std::string MeshImporter::Settings(MeshLodMode lodMode)
    {
        std::string settings = std::format("lod={},{};err={};min={};sub={};overdraw={};stride={};cmesh={};vcol=1;meshopt={}",
            kLodRatios[0], kLodRatios[1], kLodTargetError, kMinTriangleCountForLod, kMinSubMeshIndexCount,
            kOverdrawThreshold, sizeof(VertexData), CmeshFile::kVersion, MESHOPTIMIZER_VERSION);
        if (lodMode == MeshLodMode::On) {
            settings += std::format(";lodmode=on,{},keepshape,{},{},seams",
                kMinSubMeshIndexCountOn, kLodKeepShapeErrors[0], kLodKeepShapeErrors[1]);
        } else if (lodMode == MeshLodMode::Off) {
            settings += ";lodmode=off";
        }
        return settings;
    }

    bool MeshImporter::Import(const std::filesystem::path& sourcePath, const std::filesystem::path& cmeshPath,
                              MeshLodMode lodMode)
    {
        Logger& log = Logger::GetInstance();
        MeshAsset asset;
        uint32_t meshCount = 0;
        if (!AnimationLoader::LoadAllAnimations(sourcePath, asset.animations, meshCount)) {
            log.Logf(LogLevel::WARNING, LogCategory::Resource, "モデルのファイルを読めません: {}", log.PathToUtf8(sourcePath));
            return false;
        }

        if (meshCount > 0) {
            asset.model = ModelLoader::LoadModelFile(
                log.PathToUtf8(sourcePath.parent_path()), log.PathToUtf8(sourcePath.filename()));
            asset.lod0IndexCount = static_cast<uint32_t>(asset.model.indices.size());
            GenerateLods(asset.model, lodMode);
            OptimizeForGpu(asset.model);
            for (MaterialAsset& material : asset.model.materials) {
                material.baseColorTexture = ToSpelled(material.baseColorTexture);
                material.metallicRoughnessTexture = ToSpelled(material.metallicRoughnessTexture);
                material.normalTexture = ToSpelled(material.normalTexture);
                material.occlusionTexture = ToSpelled(material.occlusionTexture);
                material.emissiveTexture = ToSpelled(material.emissiveTexture);
            }
            asset.hasMesh = !asset.model.vertices.empty() && !asset.model.indices.empty();
        }

        if (!asset.hasMesh && asset.animations.empty()) {
            log.Logf(LogLevel::WARNING, LogCategory::Resource, "メッシュもアニメーションも無いので .cmesh にできません: {}",
                log.PathToUtf8(sourcePath));
            return false;
        }
        return CmeshFile::Write(cmeshPath, asset);
    }

    void MeshImporter::InitLod0(ModelData& data)
    {
        for (auto& subMesh : data.subMeshes) {
            subMesh.lods[0] = { subMesh.startIndex, subMesh.indexCount };
            subMesh.lodCount = 1;
        }
    }

    void MeshImporter::GenerateLods(ModelData& data, MeshLodMode lodMode)
    {
        // lods[0] は常に原型の範囲を指すよう先に埋めておく
        InitLod0(data);

        const size_t totalTriangles = data.indices.size() / 3;
        if (lodMode == MeshLodMode::Off || (lodMode == MeshLodMode::Auto && totalTriangles < kMinTriangleCountForLod)) {
            return;
        }
        const size_t minSubMeshIndexCount = lodMode == MeshLodMode::On ? kMinSubMeshIndexCountOn : kMinSubMeshIndexCount;
        // 「作る」のときは部品を消さず、粗く固めもせず、形を保つ簡略化だけにする
        const bool keepShape = lodMode == MeshLodMode::On;
        const unsigned int simplifyOptions = keepShape ? 0u : static_cast<unsigned int>(meshopt_SimplifyPrune);

        const size_t vertexCount = data.vertices.size();
        const float* vertexPositions = &data.vertices[0].position.x;
        // 許す誤差はモデル全体の大きさに対する割合
        const float modelScale = meshopt_simplifyScale(vertexPositions, vertexCount, sizeof(VertexData));

        // 簡略化結果は既存インデックス列の末尾へ追記する（頂点バッファは共有）
        std::vector<int32_t>& indices = data.indices;

        for (auto& subMesh : data.subMeshes) {
            if (subMesh.indexCount < minSubMeshIndexCount) {
                continue;
            }

            uint32_t previousCount = subMesh.indexCount;
            for (size_t level = 0; level < std::size(kLodRatios); ++level) {
                const size_t targetIndexCount = static_cast<size_t>(subMesh.indexCount * kLodRatios[level]) / 3 * 3;
                if (targetIndexCount < 3) {
                    break;
                }
                const float targetError = keepShape ? kLodKeepShapeErrors[level] : kLodTargetError;
                const unsigned int* sourceIndices = reinterpret_cast<const unsigned int*>(indices.data()) + subMesh.startIndex;

                std::vector<unsigned int> simplified(subMesh.indexCount);
                float resultError = 0.0f;
                // 自動のときは Prune で小さな孤立部品（葉・小石など）の除去を許す
                size_t simplifiedCount = meshopt_simplify(
                    simplified.data(),
                    sourceIndices,
                    subMesh.indexCount,
                    vertexPositions,
                    vertexCount,
                    sizeof(VertexData),
                    targetIndexCount,
                    targetError,
                    simplifyOptions,
                    &resultError);

                Logger::GetInstance().Logf(LogLevel::Trace, LogCategory::Resource, "{}",
                    std::format("LODデバッグ: SubMesh \"{}\" simplify結果 count={} target={} error={:.4f}",
                        subMesh.name, simplifiedCount, targetIndexCount, resultError));

                // 「作る」で減らせなかったときは、法線の継ぎ目をまたいで減らす
                if (keepShape && modelScale > 0.0f && simplifiedCount >= static_cast<size_t>(previousCount) * 9 / 10) {
                    simplifiedCount = SimplifyAcrossSeams(simplified, sourceIndices, subMesh.indexCount, data.vertices,
                        targetIndexCount, targetError * modelScale, &resultError);

                    Logger::GetInstance().Logf(LogLevel::Trace, LogCategory::Resource, "{}",
                        std::format("LODデバッグ: SubMesh \"{}\" 継ぎ目をまたいだ簡略化 count={} target={} error={:.4f}",
                            subMesh.name, simplifiedCount, targetIndexCount, resultError / modelScale));
                }

                // 目標に届かない（つながっていない三角形の集まりなど）か、孤立部品を全部消した（count==0）ときは
                // クラスタリング型の Sloppy 版に切り替える
                if (!keepShape && (simplifiedCount == 0 || simplifiedCount > targetIndexCount * 3 / 2)) {
                    simplifiedCount = meshopt_simplifySloppy(
                        simplified.data(),
                        sourceIndices,
                        subMesh.indexCount,
                        vertexPositions,
                        vertexCount,
                        sizeof(VertexData),
                        nullptr,
                        targetIndexCount,
                        kLodSloppyTargetError,
                        &resultError);

                    Logger::GetInstance().Logf(LogLevel::Trace, LogCategory::Resource, "{}",
                        std::format("LODデバッグ: SubMesh \"{}\" sloppyフォールバック count={} target={} error={:.4f}",
                            subMesh.name, simplifiedCount, targetIndexCount, resultError));
                }

                // 削減が 1 割未満なら段を足さない
                if (simplifiedCount == 0 || simplifiedCount >= static_cast<size_t>(previousCount) * 9 / 10) {
                    Logger::GetInstance().Logf(LogLevel::Trace, LogCategory::Resource, "{}",
                        std::format("LODデバッグ: SubMesh \"{}\" LOD段追加を棄却 count={} previousCount={} (閾値90%={})",
                            subMesh.name, simplifiedCount, previousCount, static_cast<size_t>(previousCount) * 9 / 10));
                    // 「作る」は減らせなかった段を飛ばして次の段を試す
                    if (keepShape) {
                        continue;
                    }
                    break;
                }

                SubMeshLodRange lodRange;
                lodRange.startIndex = static_cast<uint32_t>(indices.size());
                lodRange.indexCount = static_cast<uint32_t>(simplifiedCount);
                indices.insert(indices.end(),
                    reinterpret_cast<const int32_t*>(simplified.data()),
                    reinterpret_cast<const int32_t*>(simplified.data()) + simplifiedCount);

                subMesh.lods[subMesh.lodCount] = lodRange;
                ++subMesh.lodCount;
                previousCount = lodRange.indexCount;

                if (subMesh.lodCount >= SubMeshData::kMaxLodCount) {
                    break;
                }
            }

            Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::Resource, "{}",
                std::format("MeshImporter: SubMesh \"{}\" LOD生成 LOD0={} tris, LOD段数={}{}{}",
                    subMesh.name,
                    subMesh.indexCount / 3,
                    subMesh.lodCount,
                    subMesh.lodCount > 1 ? std::format(", LOD1={} tris", subMesh.lods[1].indexCount / 3) : "",
                    subMesh.lodCount > 2 ? std::format(", LOD2={} tris", subMesh.lods[2].indexCount / 3) : ""));
        }
    }

    void MeshImporter::OptimizeForGpu(ModelData& data)
    {
        const size_t vertexCount = data.vertices.size();
        if (vertexCount == 0 || data.indices.empty()) {
            return;
        }

        // indices は int32_t、meshopt は unsigned int を取る（頂点の番号は非負なので同じ幅で読み替える）
        unsigned int* indexData = reinterpret_cast<unsigned int*>(data.indices.data());
        const float* vertexPositions = &data.vertices[0].position.x;
        const size_t stride = sizeof(VertexData);

        // 各 LOD の範囲へ、頂点キャッシュ最適化 → オーバードロー最適化（どちらも頂点は動かさない）
        std::vector<unsigned int> scratch;
        for (const auto& subMesh : data.subMeshes) {
            for (uint32_t lod = 0; lod < subMesh.lodCount; ++lod) {
                const SubMeshLodRange& range = subMesh.lods[lod];
                if (range.indexCount < 3) {
                    continue;
                }
                unsigned int* rangeIndices = indexData + range.startIndex;
                scratch.assign(rangeIndices, rangeIndices + range.indexCount);
                meshopt_optimizeVertexCache(
                    rangeIndices, scratch.data(), range.indexCount, vertexCount);

                scratch.assign(rangeIndices, rangeIndices + range.indexCount);
                meshopt_optimizeOverdraw(
                    rangeIndices, scratch.data(), range.indexCount,
                    vertexPositions, vertexCount, stride, kOverdrawThreshold);
            }
        }

        // 静的モデルだけ、全 LOD・全サブメッシュのインデックスから作った並べ替えで頂点を並べ替える
        if (data.skinClusterData.empty()) {
            std::vector<unsigned int> remap(vertexCount);
            meshopt_optimizeVertexFetchRemap(
                remap.data(), indexData, data.indices.size(), vertexCount);

            // remapVertexBuffer は書き込み先がばらばらなので、別のバッファへ書いてから差し替える
            std::vector<VertexData> remappedVertices(vertexCount);
            meshopt_remapVertexBuffer(
                remappedVertices.data(), data.vertices.data(),
                vertexCount, stride, remap.data());
            data.vertices = std::move(remappedVertices);

            // 頂点の色も同じ並べ替えで並べ直す
            if (data.vertexColors.size() == vertexCount) {
                std::vector<uint32_t> remappedColors(vertexCount, 0xFFFFFFFFu);
                meshopt_remapVertexBuffer(
                    remappedColors.data(), data.vertexColors.data(),
                    vertexCount, sizeof(uint32_t), remap.data());
                data.vertexColors = std::move(remappedColors);
            }

            meshopt_remapIndexBuffer(
                indexData, indexData, data.indices.size(), remap.data());
        }
    }
}
