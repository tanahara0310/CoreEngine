#include "pch.h"
#include "ClothMesh.h"

#include "Graphics/Cloth/ClothCoarsener.h"
#include "Graphics/Cloth/ClothFollowers.h"
#include "Graphics/Cloth/ClothGrid.h"
#include "Graphics/Cloth/ClothPaint.h"
#include "Graphics/Model/ModelData.h"
#include "Graphics/Model/Skeleton/BindPoseMesh.h"
#include "Graphics/Model/Skeleton/Skeleton.h"

#include <DirectXPackedVector.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace CoreEngine
{
    namespace
    {
        using ClothGpu::ConstraintKind;
        using ClothGpu::kNoParticle;

        /// 粒子のまわりの円い面の半径（となりまでの長さに対する比）と、その上限 [m]。となりの面と重なり、どこでも重みの合計がほぼ同じになる大きさ
        constexpr float kRadiusRatio = 1.2f;
        constexpr float kMaxRadius = 0.3f;
        /// 同じ位置とみなす頂点の距離（形の大きさに対する比）
        constexpr float kWeldRatio = 1.0e-6f;
        /// 四角形の対角線とみなす辺の長さ（ほかの辺に対する比）
        constexpr float kDiagonalRatio = 1.02f;
        /// 1 枚の四角形とみなす、2 枚の三角形の向きの差の余弦
        constexpr float kFlatPairCos = 0.866f;
        /// まっすぐ並んでいるとみなす、2 本の辺の向きの余弦（150 度より開いている）
        constexpr float kStraightCos = -0.866f;
        /// 辺を固定するときに含める幅（形の大きさに対する比）
        constexpr float kEdgeRatio = 0.01f;
        /// 角を固定するときに含める幅（布の幅に対する比）
        constexpr float kCornerRatio = 0.04f;
        /// 頂点カラーと塗った値で、固定とみなす動ける割合の上限
        constexpr float kPinnedRatio = 5.0f / 255.0f;
        constexpr float kTinyLength = 1.0e-7f;

        struct Triangle {
            std::array<uint32_t, 3> particles{};
            Vector3 normal{}; ///< 長さは面積の 2 倍
        };

        /// @brief 2 つの粒子を結ぶ辺と、その両側の三角形
        struct Edge {
            uint32_t a = 0;
            uint32_t b = 0;
            float length = 0.0f;
            uint32_t triangleCount = 0;
            std::array<uint32_t, 2> triangles{};
            std::array<uint32_t, 2> opposite{}; ///< 三角形の、この辺に無い粒子
        };

        struct Link {
            uint32_t a = 0;
            uint32_t b = 0;
            float length = 0.0f;
            ConstraintKind kind = ConstraintKind::Stretch;
        };

        uint64_t PairKey(uint32_t a, uint32_t b)
        {
            return (uint64_t((std::min)(a, b)) << 32) | (std::max)(a, b);
        }

        /// @brief 布のデータを順番に作る
        class Builder {
        public:
            Builder(const ModelData& model, const Skeleton* skeleton, const Vector3& scale, const ClothShape& shape,
                std::shared_ptr<const ClothCoarseSurface> coarseSurface = nullptr)
                : model_(model), scale_(scale), shape_(shape)
            {
                mesh_.coarseSurface = std::move(coarseSurface);
                if (skeleton) {
                    mesh_.isSkinned = true;
                    bindPose_ = MakeBindPoseMesh(model, *skeleton);
                    const auto joint = skeleton->jointMap.find(shape.pinJoint);
                    pinJoint_ = (joint != skeleton->jointMap.end()) ? joint->second : -1;
                }
            }

            std::shared_ptr<const ClothMesh> Build()
            {
                WeldVertices();
                CollectTriangles();
                if (triangles_.empty()) {
                    return nullptr;
                }
                if (shape_.particleSpacing > 0.0f) {
                    Coarsen();
                }
                CollectEdges();
                NumberSheets();
                PinParticles();
                PinSeams();
                MeasurePinned();
                BuildConstraints();
                BuildTethers();
                ArrangeGroups();
                BuildParticleTriangles();
                BuildFrames();
                return std::make_shared<const ClothMesh>(std::move(mesh_));
            }

            /// @brief 布にする三角形の面積の合計 [m²]
            float MeasureArea()
            {
                WeldVertices();
                CollectTriangles();
                float area = 0.0f;
                for (const Triangle& triangle : triangles_) {
                    area += Length(triangle.normal) * 0.5f;
                }
                return area;
            }

        private:
            /// @brief 布の三角形に使う頂点を、モデルの元の位置ごとに 1 つの粒子へまとめる
            void WeldVertices()
            {
                particleOfVertex_.assign(model_.vertices.size(), kNoParticle);
                std::vector<bool> used(model_.vertices.size(), false);
                shape_.ForEachTriangle(model_, true, [&used](const std::array<uint32_t, 3>& corners) {
                    for (const uint32_t vertex : corners) {
                        used[vertex] = true;
                    }
                });

                for (size_t i = 0; i < used.size(); ++i) {
                    if (used[i]) {
                        localBounds_ = localBounds_.Including(LocalPosition(i));
                        weldBounds_ = weldBounds_.Including(PositionOf(model_.vertices[i]));
                    }
                }
                extent_ = LongestSide(localBounds_);
                inverseCell_ = 1.0f / (LongestSide(weldBounds_) * kWeldRatio);

                for (size_t i = 0; i < used.size(); ++i) {
                    if (!used[i]) {
                        continue;
                    }
                    const auto [it, inserted] = cells_.try_emplace(WeldKey(i), uint32_t(mesh_.particles.size()));
                    if (inserted) {
                        const Vector3 local = LocalPosition(i);
                        ClothGpu::Particle particle;
                        particle.restPosition = local;
                        particle.modelVertex = uint32_t(i);
                        mesh_.particles.push_back(particle);
                        positions_.push_back(local * scale_);
                    }
                    particleOfVertex_[i] = it->second;
                }
            }

            /// @brief つぶれた三角形と、同じ 3 つの粒子を使う 2 枚目を除いて集める
            void CollectTriangles()
            {
                std::unordered_set<ClothCell, ClothCellHash> seen;
                shape_.ForEachTriangle(model_, true, [this, &seen](const std::array<uint32_t, 3>& corners) {
                    Triangle triangle;
                    for (size_t i = 0; i < 3; ++i) {
                        triangle.particles[i] = particleOfVertex_[corners[i]];
                    }
                    const auto [a, b, c] = triangle.particles;
                    if (a == b || b == c || c == a) {
                        return;
                    }
                    triangle.normal = Cross(positions_[b] - positions_[a], positions_[c] - positions_[a]);
                    const float doubledArea = Length(triangle.normal);
                    if (doubledArea <= kTinyLength * kTinyLength) {
                        return;
                    }
                    std::array<uint32_t, 3> sorted = triangle.particles;
                    std::sort(sorted.begin(), sorted.end());
                    if (!seen.insert(ClothCell{ sorted[0], sorted[1], sorted[2] }).second) {
                        return;
                    }
                    for (const uint32_t particle : triangle.particles) {
                        mesh_.particles[particle].area += doubledArea / 6.0f;
                        ++mesh_.particles[particle].triangleCount;
                    }
                    triangles_.push_back(triangle);
                });
            }

            /// @brief 粒子をまばらに選び直し、三角形をその粒子の面に置き換える
            void Coarsen()
            {
                std::vector<bool> isSeam(positions_.size(), false);
                shape_.ForEachTriangle(model_, false, [this, &isSeam](const std::array<uint32_t, 3>& corners) {
                    for (const uint32_t vertex : corners) {
                        if (const auto it = cells_.find(WeldKey(vertex)); it != cells_.end()) {
                            isSeam[it->second] = true;
                        }
                    }
                });
                if (!mesh_.coarseSurface) {
                    std::optional<ClothCoarsening> coarsening =
                        CoarsenCloth(positions_, CollectCorners(), isSeam, shape_.particleSpacing);
                    if (!coarsening) {
                        return;
                    }
                    newSurface_ = std::make_shared<ClothCoarseSurface>();
                    newSurface_->coarsening = std::move(*coarsening);
                    mesh_.coarseSurface = newSurface_;
                }
                const ClothCoarsening& coarse = mesh_.coarseSurface->coarsening;

                std::vector<ClothGpu::Particle> particles;
                std::vector<Vector3> positions;
                for (size_t i = 0; i < coarse.sources.size(); ++i) {
                    ClothGpu::Particle particle = mesh_.particles[coarse.sources[i]];
                    particle.area = coarse.areas[i];
                    particle.triangleCount = 0;
                    particles.push_back(particle);
                    positions.push_back(positions_[coarse.sources[i]]);
                }
                triangles_.clear();
                for (const std::array<uint32_t, 3>& corners : coarse.triangles) {
                    const auto& [a, b, c] = corners;
                    triangles_.push_back({ corners, Cross(positions[b] - positions[a], positions[c] - positions[a]) });
                    for (const uint32_t particle : corners) {
                        ++particles[particle].triangleCount;
                    }
                }
                mesh_.particles = std::move(particles);
                mesh_.layerDepth = coarse.layerDepth;
                fine_ = FinePoints{ std::move(positions_), particleOfVertex_, std::move(isSeam), coarse.sources };
                positions_ = std::move(positions);
                for (uint32_t& particle : particleOfVertex_) {
                    particle = (particle != kNoParticle) ? coarse.owners[particle] : kNoParticle;
                }
                for (auto& [cell, particle] : cells_) {
                    particle = coarse.owners[particle];
                }
            }

            void CollectEdges()
            {
                std::unordered_map<uint64_t, uint32_t> indices;
                for (uint32_t t = 0; t < uint32_t(triangles_.size()); ++t) {
                    const auto& corners = triangles_[t].particles;
                    for (size_t i = 0; i < 3; ++i) {
                        const uint32_t a = corners[i];
                        const uint32_t b = corners[(i + 1) % 3];
                        const auto [it, inserted] = indices.try_emplace(PairKey(a, b), uint32_t(edges_.size()));
                        if (inserted) {
                            Edge edge;
                            edge.a = (std::min)(a, b);
                            edge.b = (std::max)(a, b);
                            edge.length = Distance(positions_[a], positions_[b]);
                            edges_.push_back(edge);
                        }
                        Edge& edge = edges_[it->second];
                        if (edge.triangleCount < 2) {
                            edge.triangles[edge.triangleCount] = t;
                            edge.opposite[edge.triangleCount] = corners[(i + 2) % 3];
                        }
                        ++edge.triangleCount;
                    }
                }
            }

            /// @brief 辺でつながった粒子に、同じ番号を付ける（番号は、つながりの代表の粒子の番号）
            void NumberSheets()
            {
                std::vector<uint32_t> roots(mesh_.particles.size());
                std::iota(roots.begin(), roots.end(), 0u);
                const auto find = [&roots](uint32_t particle) {
                    while (roots[particle] != particle) {
                        roots[particle] = roots[roots[particle]];
                        particle = roots[particle];
                    }
                    return particle;
                };
                for (const Edge& edge : edges_) {
                    roots[find(edge.a)] = find(edge.b);
                }
                for (uint32_t i = 0; i < uint32_t(roots.size()); ++i) {
                    mesh_.particles[i].sheet = find(i);
                }
            }

            void PinParticles()
            {
                const Vector3 size = localBounds_.GetSize();
                const float tolerance = extent_ * kEdgeRatio;
                // 縦は Y（厚みが無ければ Z）、横は X（厚みが無ければ Z）で見る
                const auto height = (size.y > tolerance) ? &Vector3::y : &Vector3::z;
                const auto width = (size.x > tolerance) ? &Vector3::x : &Vector3::z;
                const Vector3& low = localBounds_.min;
                const Vector3& high = localBounds_.max;
                const float corner = (std::max)((high.*width - low.*width) * kCornerRatio, tolerance);

                const auto isPinned = [&](const Vector3& p) {
                    const bool top = p.*height >= high.*height - tolerance;
                    switch (shape_.pinMode) {
                    case ClothPinMode::TopEdge:    return top;
                    case ClothPinMode::BottomEdge: return p.*height <= low.*height + tolerance;
                    case ClothPinMode::LeftEdge:   return p.*width <= low.*width + tolerance;
                    case ClothPinMode::RightEdge:  return p.*width >= high.*width - tolerance;
                    case ClothPinMode::TopCorners:
                        return top && (p.*width <= low.*width + corner || p.*width >= high.*width - corner);
                    default: return false;
                    }
                };
                for (ClothGpu::Particle& particle : mesh_.particles) {
                    // 三角形を持たない粒子は重さが決まらないので、持ち主と一緒に動かす
                    if (isPinned(particle.restPosition) || particle.area <= 0.0f) {
                        particle.flags |= ClothGpu::kParticlePinned;
                    }
                }
                if (shape_.pinMode == ClothPinMode::VertexColor && model_.vertexColors.size() == model_.vertices.size()) {
                    PinByVertexColor();
                } else if (shape_.pinMode == ClothPinMode::JointDistance && pinJoint_ >= 0) {
                    PinByJointDistance();
                } else if (shape_.pinMode == ClothPinMode::Painted && shape_.paint) {
                    for (ClothGpu::Particle& particle : mesh_.particles) {
                        LimitDistance(particle, shape_.paint->Sample(PositionOf(model_.vertices[particle.modelVertex])));
                    }
                }
            }

            /// @brief 頂点カラーの赤が 0 の所を固定し、赤いほど遠くまで動けるようにする
            void PinByVertexColor()
            {
                for (size_t v = 0; v < particleOfVertex_.size(); ++v) {
                    // 粗い布では、粒子に選んだ所の頂点の色だけを使う
                    if (particleOfVertex_[v] == kNoParticle
                        || (fine_ && fine_->points[v] != fine_->sources[particleOfVertex_[v]])) {
                        continue;
                    }
                    LimitDistance(mesh_.particles[particleOfVertex_[v]], float(model_.vertexColors[v] & 0xffu) / 255.0f);
                }
            }

            /// @brief 粒子の動ける割合を ratio までにし、ほとんど動けなければ固定する
            static void LimitDistance(ClothGpu::Particle& particle, float ratio)
            {
                particle.distanceRatio = (std::min)(particle.distanceRatio, ratio);
                if (ratio <= kPinnedRatio) {
                    particle.flags |= ClothGpu::kParticlePinned;
                }
            }

            /// @brief 骨に近い所を固定し、骨から遠いほど遠くまで動けるようにする
            void PinByJointDistance()
            {
                const Vector3 joint = bindPose_->joints[size_t(pinJoint_)].GetTranslation() * scale_;
                float farthest = 0.0f;
                for (const Vector3& position : positions_) {
                    farthest = (std::max)(farthest, Distance(position, joint));
                }
                const float range = (std::max)(farthest - shape_.pinRadius, kTinyLength);
                for (size_t i = 0; i < mesh_.particles.size(); ++i) {
                    const float beyond = Distance(positions_[i], joint) - shape_.pinRadius;
                    mesh_.particles[i].distanceRatio = std::clamp(beyond / range, 0.0f, 1.0f);
                    if (beyond <= 0.0f) {
                        mesh_.particles[i].flags |= ClothGpu::kParticlePinned;
                    }
                }
            }

            /// @brief 布でない部分と同じ位置にある粒子を固定する
            void PinSeams()
            {
                mesh_.isSeam.assign(mesh_.particles.size(), false);
                if (shape_.pinMode == ClothPinMode::None) {
                    return;
                }
                shape_.ForEachTriangle(model_, false, [this](const std::array<uint32_t, 3>& corners) {
                    for (const uint32_t vertex : corners) {
                        if (const auto it = cells_.find(WeldKey(vertex)); it != cells_.end()) {
                            mesh_.particles[it->second].flags |= ClothGpu::kParticlePinned;
                            mesh_.isSeam[it->second] = true;
                        }
                    }
                });
            }

            void MeasurePinned()
            {
                for (ClothGpu::Particle& particle : mesh_.particles) {
                    mesh_.restBounds = mesh_.restBounds.Including(particle.restPosition);
                    if (IsPinned(particle)) {
                        particle.distanceRatio = 0.0f;
                        mesh_.pinnedBounds = mesh_.pinnedBounds.Including(particle.restPosition);
                        ++mesh_.pinnedCount;
                    }
                }
            }

            /// @brief 辺が、1 枚の平らな四角形を分ける対角線か
            bool IsQuadDiagonal(const Edge& edge) const
            {
                if (edge.triangleCount != 2) {
                    return false;
                }
                const Vector3& n0 = triangles_[edge.triangles[0]].normal;
                const Vector3& n1 = triangles_[edge.triangles[1]].normal;
                if (Dot(n0, n1) < kFlatPairCos * Length(n0) * Length(n1)) {
                    return false;
                }
                for (const uint32_t opposite : edge.opposite) {
                    if (edge.length < Distance(positions_[edge.a], positions_[opposite]) * kDiagonalRatio
                        || edge.length < Distance(positions_[edge.b], positions_[opposite]) * kDiagonalRatio) {
                        return false;
                    }
                }
                return true;
            }

            void AddLink(uint32_t a, uint32_t b, ConstraintKind kind)
            {
                if (a == b || (IsPinned(mesh_.particles[a]) && IsPinned(mesh_.particles[b]))) {
                    return;
                }
                const float length = Distance(positions_[a], positions_[b]);
                if (length <= kTinyLength || !linked_.insert(PairKey(a, b)).second) {
                    return;
                }
                links_.push_back({ (std::min)(a, b), (std::max)(a, b), length, kind });
            }

            void BuildConstraints()
            {
                std::vector<std::vector<uint32_t>> neighbors(mesh_.particles.size());
                std::vector<float> lengths(mesh_.particles.size(), 0.0f); // となりまでの長さの合計
                std::vector<const Edge*> diagonals;
                std::vector<const Edge*> sides;
                for (const Edge& edge : edges_) {
                    if (IsQuadDiagonal(edge)) {
                        diagonals.push_back(&edge);
                        continue;
                    }
                    sides.push_back(&edge);
                    neighbors[edge.a].push_back(edge.b);
                    neighbors[edge.b].push_back(edge.a);
                    lengths[edge.a] += edge.length;
                    lengths[edge.b] += edge.length;
                }
                for (size_t i = 0; i < neighbors.size(); ++i) {
                    const float spacing = lengths[i] / float((std::max)(neighbors[i].size(), size_t(1)));
                    mesh_.particles[i].radius = (std::min)(spacing * kRadiusRatio, kMaxRadius);
                    mesh_.maxRadius = (std::max)(mesh_.maxRadius, mesh_.particles[i].radius);
                }

                for (const Edge* edge : sides) {
                    AddLink(edge->a, edge->b, ConstraintKind::Stretch);
                }
                for (const Edge* edge : diagonals) {
                    AddLink(edge->a, edge->b, ConstraintKind::Shear);
                    AddLink(edge->opposite[0], edge->opposite[1], ConstraintKind::Shear);
                }

                // 曲がり：まっすぐ並んだ 3 つの粒子の両端を結ぶ
                std::vector<uint32_t> straightNeighbors(mesh_.particles.size(), 0); // まっすぐ向かい側にもとなりがある、となりの数
                for (uint32_t center = 0; center < uint32_t(neighbors.size()); ++center) {
                    for (const uint32_t from : neighbors[center]) {
                        const Vector3 toFrom = Normalize(positions_[from] - positions_[center]);
                        uint32_t best = kNoParticle;
                        float bestCos = kStraightCos;
                        for (const uint32_t to : neighbors[center]) {
                            const float cosine = Dot(toFrom, Normalize(positions_[to] - positions_[center]));
                            if (cosine < bestCos) {
                                bestCos = cosine;
                                best = to;
                            }
                        }
                        if (best != kNoParticle) {
                            ++straightNeighbors[center];
                            AddLink(from, best, ConstraintKind::Bend);
                        }
                    }
                }
                // 並びが 2 方向に取れない粒子どうしの辺は、両側の三角形の先を結ぶ
                for (const Edge* edge : sides) {
                    if (edge->triangleCount >= 2 && straightNeighbors[edge->a] < 4 && straightNeighbors[edge->b] < 4) {
                        AddLink(edge->opposite[0], edge->opposite[1], ConstraintKind::Bend);
                    }
                }

                neighbors_ = std::move(neighbors);
            }

            /// @brief 粒子ごとに、最も近い固定粒子と、そこまでの布の上の距離を求める
            void BuildTethers()
            {
                const size_t count = mesh_.particles.size();
                std::vector<std::vector<std::pair<uint32_t, float>>> paths(count);
                for (const Link& link : links_) {
                    if (link.kind != ConstraintKind::Bend) {
                        paths[link.a].emplace_back(link.b, link.length);
                        paths[link.b].emplace_back(link.a, link.length);
                    }
                }

                using Entry = std::pair<float, uint32_t>;
                std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
                std::vector<float> distances(count, (std::numeric_limits<float>::max)());
                for (uint32_t i = 0; i < uint32_t(count); ++i) {
                    if (IsPinned(mesh_.particles[i])) {
                        distances[i] = 0.0f;
                        mesh_.particles[i].tetherAnchor = i;
                        queue.emplace(0.0f, i);
                    }
                }
                while (!queue.empty()) {
                    const auto [distance, from] = queue.top();
                    queue.pop();
                    if (distance > distances[from]) {
                        continue;
                    }
                    for (const auto& [to, length] : paths[from]) {
                        const float next = distance + length;
                        if (next < distances[to]) {
                            distances[to] = next;
                            mesh_.particles[to].tetherAnchor = mesh_.particles[from].tetherAnchor;
                            queue.emplace(next, to);
                        }
                    }
                }
                for (size_t i = 0; i < count; ++i) {
                    ClothGpu::Particle& particle = mesh_.particles[i];
                    if (particle.tetherAnchor == kNoParticle) {
                        ++mesh_.freeCount;
                        continue;
                    }
                    particle.tetherLength = distances[i];
                    mesh_.reach = (std::max)(mesh_.reach, distances[i]);
                }
            }

            /// @brief 向きの近い制約を並べるための番号
            int DirectionKey(const Link& link) const
            {
                Vector3 d = (positions_[link.b] - positions_[link.a]) * (2.0f / link.length);
                std::array<int, 3> steps{ int(std::lround(d.x)), int(std::lround(d.y)), int(std::lround(d.z)) };
                const auto first = std::find_if(steps.begin(), steps.end(), [](int step) { return step != 0; });
                if (first != steps.end() && *first < 0) {
                    for (int& step : steps) {
                        step = -step;
                    }
                }
                return (steps[0] + 2) * 25 + (steps[1] + 2) * 5 + (steps[2] + 2);
            }

            /// @brief 同じ粒子に触らない制約どうしのグループへ、順番に入れる
            /// @param separateKinds 制約の種類ごとに別のグループにするか
            /// @return 使ったグループの数
            uint32_t AssignGroups(bool separateKinds, std::vector<uint32_t>& groups) const
            {
                groups.assign(links_.size(), 0);
                std::vector<uint64_t> usedGroups(mesh_.particles.size(), 0);
                uint32_t groupCount = 0;
                uint32_t firstGroup = 0;
                for (size_t i = 0; i < links_.size(); ++i) {
                    const Link& link = links_[i];
                    if (separateKinds && i > 0 && links_[i - 1].kind != link.kind) {
                        firstGroup = groupCount;
                        std::fill(usedGroups.begin(), usedGroups.end(), uint64_t(0));
                    }
                    const uint64_t used = usedGroups[link.a] | usedGroups[link.b];
                    uint32_t group = firstGroup;
                    while (group < 64 && ((used >> group) & 1u) != 0) {
                        ++group;
                    }
                    groups[i] = group;
                    groupCount = (std::max)(groupCount, group + 1);
                    if (group < 64) {
                        usedGroups[link.a] |= uint64_t(1) << group;
                        usedGroups[link.b] |= uint64_t(1) << group;
                    }
                }
                return groupCount;
            }

            void ArrangeGroups()
            {
                std::vector<int> keys(links_.size());
                std::vector<uint32_t> order(links_.size());
                for (uint32_t i = 0; i < uint32_t(links_.size()); ++i) {
                    order[i] = i;
                    keys[i] = int(links_[i].kind) * 1000 + DirectionKey(links_[i]);
                }
                std::stable_sort(order.begin(), order.end(), [&keys](uint32_t l, uint32_t r) { return keys[l] < keys[r]; });
                std::vector<Link> sorted;
                sorted.reserve(links_.size());
                for (const uint32_t index : order) {
                    sorted.push_back(links_[index]);
                }
                links_ = std::move(sorted);

                std::vector<uint32_t> groups;
                uint32_t groupCount = AssignGroups(true, groups);
                if (groupCount > ClothMesh::kMaxGroups) {
                    groupCount = (std::min)(AssignGroups(false, groups), ClothMesh::kMaxGroups);
                }

                std::vector<uint32_t> cursors(groupCount + 2, 0);
                for (uint32_t& group : groups) {
                    group = (std::min)(group, groupCount);
                    ++cursors[group + 1];
                }
                for (size_t i = 1; i < cursors.size(); ++i) {
                    cursors[i] += cursors[i - 1];
                }
                mesh_.groupOffsets.assign(cursors.begin(), cursors.begin() + groupCount + 1);
                mesh_.constraints.resize(links_.size());
                for (size_t i = 0; i < links_.size(); ++i) {
                    const Link& link = links_[i];
                    mesh_.constraints[cursors[groups[i]]++] = { link.a, link.b, link.length, uint32_t(link.kind) };
                }
            }

            void BuildParticleTriangles()
            {
                uint32_t begin = 0;
                std::vector<uint32_t> cursors(mesh_.particles.size());
                for (size_t i = 0; i < mesh_.particles.size(); ++i) {
                    mesh_.particles[i].triangleBegin = begin;
                    cursors[i] = begin;
                    begin += mesh_.particles[i].triangleCount;
                }
                mesh_.particleTriangles.resize(begin);
                for (const Triangle& triangle : triangles_) {
                    for (size_t i = 0; i < 3; ++i) {
                        mesh_.particleTriangles[cursors[triangle.particles[i]]++] =
                            { triangle.particles[(i + 1) % 3], triangle.particles[(i + 2) % 3] };
                    }
                }
            }

            /// @brief 向きを八面体の写像で正方形の座標にし、16 ビットずつ詰める（戻すのは ClothNeighbors.hlsli）
            static uint32_t PackDirection(const Vector3& direction)
            {
                const float sum = std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z);
                float x = direction.x / sum;
                float y = direction.y / sum;
                if (direction.z < 0.0f) {
                    const float folded = std::copysign(1.0f - std::abs(y), x);
                    y = std::copysign(1.0f - std::abs(x), y);
                    x = folded;
                }
                return DirectX::PackedVector::XMSHORTN2(x, y).v;
            }

            /// @brief 粒子ごとに接線の向きを決めるとなりを選び、頂点の法線と接線をその枠の成分で覚える
            void BuildFrames()
            {
                std::vector<Vector3> normals(mesh_.particles.size());
                for (const Triangle& triangle : triangles_) {
                    for (const uint32_t particle : triangle.particles) {
                        normals[particle] += triangle.normal;
                    }
                }

                std::vector<Vector3> tangents(mesh_.particles.size());
                for (uint32_t i = 0; i < uint32_t(mesh_.particles.size()); ++i) {
                    ClothGpu::Particle& particle = mesh_.particles[i];
                    normals[i] = (Length(normals[i]) > 0.0f) ? Normalize(normals[i]) : Vector3{ 0.0f, 0.0f, 1.0f };
                    particle.restNormal = PackDirection(
                        Vector3{ normals[i].x / scale_.x, normals[i].y / scale_.y, normals[i].z / scale_.z });
                    particle.frameNeighbor = i;
                    tangents[i] = Vector3{ 1.0f, 0.0f, 0.0f };
                    float best = 0.0f;
                    for (const uint32_t neighbor : neighbors_[i]) {
                        const Vector3 direction = Normalize(positions_[neighbor] - positions_[i]);
                        const Vector3 flat = direction - normals[i] * Dot(direction, normals[i]);
                        const float length = Length(flat);
                        if (length > best + 0.01f) {
                            best = length;
                            particle.frameNeighbor = neighbor;
                            tangents[i] = flat / length;
                        }
                    }
                }

                if (fine_) {
                    BuildFollowers(normals);
                }
                for (size_t v = 0; v < particleOfVertex_.size() && !fine_; ++v) {
                    if (particleOfVertex_[v] == kNoParticle) {
                        continue;
                    }
                    const VertexData& source = PosedVertex(v);
                    ClothGpu::Vertex vertex;
                    vertex.modelVertex = uint32_t(v);
                    vertex.particle = particleOfVertex_[v];
                    const Vector3& n = normals[vertex.particle];
                    const Vector3& t = tangents[vertex.particle];
                    const Vector3 b = Cross(n, t);
                    const auto toFrame = [&](const Vector3& direction, const Vector3& fallback) {
                        const Vector3 unit = (Length(direction) > 0.0f) ? Normalize(direction) : fallback;
                        return Vector3{ Dot(unit, t), Dot(unit, b), Dot(unit, n) };
                    };
                    vertex.normal = toFrame(
                        { source.normal.x / scale_.x, source.normal.y / scale_.y, source.normal.z / scale_.z }, n);
                    vertex.tangent = toFrame(source.tangent * scale_, t);
                    mesh_.vertices.push_back(vertex);
                }
                mesh_.clothVertexCount = uint32_t(mesh_.vertices.size());
                // 骨で動くモデルの布でない頂点は、骨の変形が書く
                for (size_t v = 0; v < particleOfVertex_.size() && !mesh_.isSkinned; ++v) {
                    if (particleOfVertex_[v] == kNoParticle) {
                        ClothGpu::Vertex vertex;
                        vertex.modelVertex = uint32_t(v);
                        vertex.particle = kNoParticle;
                        mesh_.vertices.push_back(vertex);
                    }
                }
            }

            /// @brief 布の頂点を全部、粒子の面に付いて行かせる
            /// @param normals 粒子ごとの法線（長さ 1）
            void BuildFollowers(const std::vector<Vector3>& normals)
            {
                const std::vector<std::array<uint32_t, 3>> triangles = CollectCorners();
                const ClothSurface surface{ positions_, normals, triangles };
                if (newSurface_) {
                    newSurface_->followers = AttachToCloth(surface, MakeFollowerPoints());
                }

                std::vector<ClothGpu::Follower> placed = mesh_.coarseSurface->followers;
                for (size_t i = 0; i < placed.size(); ++i) {
                    // 固定した粒子に付いた分と、布でない部分につながる所は、骨か持ち主の動きだけで決まる位置に合わせる
                    const std::array<float, 3> weights{
                        1.0f - placed[i].weightB - placed[i].weightC, placed[i].weightB, placed[i].weightC };
                    placed[i].follow = 0.0f;
                    for (size_t k = 0; k < 3 && !(fine_->isSeam[i] && shape_.pinMode != ClothPinMode::None); ++k) {
                        placed[i].follow += IsPinned(mesh_.particles[placed[i].particles[k]]) ? 0.0f : weights[k];
                    }
                }

                for (size_t v = 0; v < particleOfVertex_.size(); ++v) {
                    if (particleOfVertex_[v] == kNoParticle) {
                        continue;
                    }
                    const VertexData& source = PosedVertex(v);
                    ClothGpu::Follower follower = placed[fine_->points[v]];
                    const auto toFrame = [&](const Vector3& direction) {
                        return Length(direction) > 0.0f ? ToFollowerFrame(surface, follower, Normalize(direction)) : Vector3{};
                    };
                    follower.modelVertex = uint32_t(v);
                    follower.normal = toFrame(
                        { source.normal.x / scale_.x, source.normal.y / scale_.y, source.normal.z / scale_.z });
                    follower.tangent = toFrame(source.tangent * scale_);
                    mesh_.followers.push_back(follower);
                }
            }

            /// @brief 面に付いて行かせる点（頂点をまとめた点ごと）
            std::vector<ClothFollowerPoint> MakeFollowerPoints() const
            {
                std::vector<ClothFollowerPoint> points(fine_->positions.size());
                for (size_t i = 0; i < points.size(); ++i) {
                    points[i].position = fine_->positions[i];
                }
                for (size_t v = 0; v < particleOfVertex_.size(); ++v) {
                    if (particleOfVertex_[v] != kNoParticle) {
                        points[fine_->points[v]].owner = particleOfVertex_[v];
                    }
                }
                return points;
            }

            /// @brief 三角形ごとの、粒子の番号
            std::vector<std::array<uint32_t, 3>> CollectCorners() const
            {
                std::vector<std::array<uint32_t, 3>> corners;
                corners.reserve(triangles_.size());
                for (const Triangle& triangle : triangles_) {
                    corners.push_back(triangle.particles);
                }
                return corners;
            }

            static Vector3 PositionOf(const VertexData& vertex)
            {
                return { vertex.position.x, vertex.position.y, vertex.position.z };
            }

            static float LongestSide(const BoundingBox& box)
            {
                const Vector3 size = box.IsValid() ? box.GetSize() : Vector3{};
                return (std::max)({ size.x, size.y, size.z, 1.0e-6f });
            }

            /// @brief 布の最初の形の頂点（骨で動くモデルは、骨の初期の姿勢）
            const VertexData& PosedVertex(size_t vertex) const
            {
                return bindPose_ ? bindPose_->vertices[vertex] : model_.vertices[vertex];
            }

            Vector3 LocalPosition(size_t vertex) const { return PositionOf(PosedVertex(vertex)); }

            /// @brief モデルの元の位置が同じ頂点を見分ける番号
            ClothCell WeldKey(size_t vertex) const
            {
                const Vector3 offset = (PositionOf(model_.vertices[vertex]) - weldBounds_.min) * inverseCell_;
                return { std::llround(offset.x), std::llround(offset.y), std::llround(offset.z) };
            }

            static bool IsPinned(const ClothGpu::Particle& particle)
            {
                return (particle.flags & ClothGpu::kParticlePinned) != 0;
            }

            const ModelData& model_;
            const Vector3 scale_;
            const ClothShape& shape_;
            std::optional<BindPoseMesh> bindPose_;   ///< 骨の初期の姿勢の形（骨で動くモデルだけ）
            int32_t pinJoint_ = -1;                  ///< shape_.pinJoint の番号（無ければ -1）

            ClothMesh mesh_;
            BoundingBox localBounds_;                ///< 布の最初の形を囲む箱（モデルのローカル座標）
            float extent_ = 0.0f;                    ///< その箱のいちばん長い辺
            BoundingBox weldBounds_;                 ///< 布の頂点の、モデルの元の位置を囲む箱
            float inverseCell_ = 0.0f;               ///< 同じ位置とみなす距離の逆数
            std::unordered_map<ClothCell, uint32_t, ClothCellHash> cells_; ///< 元の位置 → 粒子
            std::vector<uint32_t> particleOfVertex_; ///< 頂点 → 粒子（布でない頂点は kNoParticle）
            std::vector<Vector3> positions_;         ///< 拡大率を掛けた粒子の位置 [m]
            std::vector<Triangle> triangles_;
            std::vector<Edge> edges_;
            std::vector<std::vector<uint32_t>> neighbors_; ///< 対角線でない辺でつながる粒子
            std::vector<Link> links_;
            std::unordered_set<uint64_t> linked_;    ///< もう結んだ粒子の組

            /// @brief 粒子をまばらに選ぶ前の、頂点をまとめた点
            struct FinePoints {
                std::vector<Vector3> positions;      ///< 拡大率を掛けた位置 [m]
                std::vector<uint32_t> points;        ///< 頂点 → 点（布でない頂点は kNoParticle）
                std::vector<bool> isSeam;            ///< 布でない部分とつながっているか
                std::vector<uint32_t> sources;       ///< 粒子 → 選んだ点
            };
            std::optional<FinePoints> fine_;         ///< 粗い布のときだけ
            std::shared_ptr<ClothCoarseSurface> newSurface_; ///< 今回作っている mesh_.coarseSurface（使い回すときは無い）
        };
    }

    bool ClothShape::IsClothMaterial(const ModelData& model, uint32_t materialIndex) const
    {
        return materials.empty() || (materialIndex < model.materials.size()
            && std::find(materials.begin(), materials.end(), model.materials[materialIndex].name) != materials.end());
    }

    void ClothShape::ForEachTriangle(const ModelData& model, bool isCloth,
        const std::function<void(const std::array<uint32_t, 3>&)>& fn) const
    {
        const size_t vertexCount = model.vertices.size();
        for (const SubMeshData& subMesh : model.subMeshes) {
            if (IsClothMaterial(model, subMesh.materialIndex) != isCloth) {
                continue;
            }
            const size_t end = (std::min)(size_t(subMesh.startIndex) + subMesh.indexCount, model.indices.size());
            for (size_t i = subMesh.startIndex; i + 2 < end; i += 3) {
                const std::array<uint32_t, 3> corners{
                    uint32_t(model.indices[i]), uint32_t(model.indices[i + 1]), uint32_t(model.indices[i + 2]) };
                if (corners[0] < vertexCount && corners[1] < vertexCount && corners[2] < vertexCount) {
                    fn(corners);
                }
            }
        }
    }

    std::shared_ptr<const ClothMesh> ClothMesh::Build(const ModelData& model, const Skeleton* skeleton,
        const Vector3& scale, const ClothShape& shape, std::shared_ptr<const ClothCoarseSurface> coarseSurface)
    {
        return Builder(model, skeleton, scale, shape, std::move(coarseSurface)).Build();
    }

    float ClothMesh::EstimateSpacing(const ModelData& model, const Skeleton* skeleton, const Vector3& scale,
        const ClothShape& shape, uint32_t count)
    {
        // 正三角形に並べた粒子 1 つが受け持つ面積は、間隔の 2 乗の 0.866 倍
        ClothShape trial = shape;
        trial.particleSpacing =
            std::sqrt(Builder(model, skeleton, scale, shape).MeasureArea() / (0.866f * static_cast<float>(count)));
        const std::shared_ptr<const ClothMesh> mesh = Build(model, skeleton, scale, trial);
        // 厚みのある服や縁の多い形では数がずれるので、作ってみた数で合わせる
        return mesh ? trial.particleSpacing * std::sqrt(float(mesh->particles.size()) / float(count)) : 0.0f;
    }
}
