#include "pch.h"
#include "ClothCoarsener.h"

#include "Graphics/Cloth/ClothGrid.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kNone = 0xffffffffu;
        constexpr float kUnreached = (std::numeric_limits<float>::max)();

        /// 面の中の点どうしを離す距離（間隔に対する比）
        constexpr float kInteriorRatio = 0.8f;
        /// 縁の角とみなす折れ（45 度）の余弦と、角どうしを離す距離（間隔に対する比）
        constexpr float kCornerCos = 0.7071f;
        constexpr float kCornerRatio = 0.5f;
        /// 周がこれより短い縁は、縁とみなさない（間隔に対する比）
        constexpr float kSmallLoopRatio = 2.0f;
        /// 厚みとみなす、背中合わせの面の距離の上限（間隔に対する比と、長さ [m]）
        constexpr float kLayerRatio = 0.5f;
        constexpr float kMaxLayerDepth = 0.03f;
        /// 背中合わせとみなす向きの余弦（向きの差が 135 度を超える）
        constexpr float kOppositeCos = -0.7071f;
        /// となりの三角形でも、折り返しとみなして同じ側にしない向きの余弦（向きの差が 120 度を超える）
        constexpr float kFoldedCos = -0.5f;
        /// 面の中の点を、受け持つ範囲の真ん中へ寄せる回数
        constexpr int kRelaxCount = 2;
        /// 面が残らないとき、間隔を半分にしてやり直す回数
        constexpr int kMaxAttempts = 4;

        using Corners = std::array<uint32_t, 3>;

        struct Edge {
            uint32_t a = 0;
            uint32_t b = 0;
            std::vector<uint32_t> triangles;
        };

        /// @brief つながる物を 1 つの組にまとめ、組の中を 2 つの側に分ける
        class SidedSets {
        public:
            struct Place {
                uint32_t set = 0;  ///< 組の番号
                uint32_t side = 0; ///< 組の中の側（0 か 1）
            };

            explicit SidedSets(size_t count) : parents_(count), sides_(count, 0)
            {
                std::iota(parents_.begin(), parents_.end(), 0u);
            }

            Place Find(uint32_t index)
            {
                Place place{ index, 0 };
                while (parents_[place.set] != place.set) {
                    place.side ^= sides_[place.set];
                    place.set = parents_[place.set];
                }
                for (uint32_t side = place.side; parents_[index] != index;) {
                    const uint32_t next = parents_[index];
                    parents_[index] = place.set;
                    side ^= std::exchange(sides_[index], side);
                    index = next;
                }
                return place;
            }

            /// @brief a と b を、同じ側か反対の側にする（もう同じ組にいるときは、何もしない）
            void Unite(uint32_t a, uint32_t b, bool isOpposite)
            {
                const Place placeA = Find(a);
                const Place placeB = Find(b);
                if (placeA.set != placeB.set) {
                    parents_[placeB.set] = placeA.set;
                    sides_[placeB.set] = placeA.side ^ placeB.side ^ (isOpposite ? 1u : 0u);
                }
            }

        private:
            std::vector<uint32_t> parents_;
            std::vector<uint32_t> sides_; ///< 親と反対の側なら 1
        };

        /// @brief 粗い面を順番に作る
        class Coarsener {
        public:
            Coarsener(std::span<const Vector3> positions, std::span<const Corners> triangles,
                const std::vector<bool>& isSeam, float spacing)
                : positions_(positions), triangles_(triangles), isSeam_(isSeam), spacing_(spacing)
                , layerLimit_((std::min)(spacing * kLayerRatio, kMaxLayerDepth))
            {
            }

            ClothCoarsening Run()
            {
                MeasureTriangles();
                CollectEdges();
                FindInnerLayer();
                BuildGraph();
                SampleBoundary();
                SampleInterior();
                for (int i = 0; i < kRelaxCount; ++i) {
                    Relax();
                }
                AttachInnerPoints();
                return Assemble();
            }

        private:
            struct Neighbor {
                uint32_t point = 0;
                float length = 0.0f;
            };

            void MeasureTriangles()
            {
                normals_.reserve(triangles_.size());
                areas_.reserve(triangles_.size());
                pointTriangles_.resize(positions_.size());
                float total = 0.0f;
                for (uint32_t t = 0; t < uint32_t(triangles_.size()); ++t) {
                    const auto& [a, b, c] = triangles_[t];
                    const Vector3 cross = Cross(positions_[b] - positions_[a], positions_[c] - positions_[a]);
                    normals_.push_back(Normalize(cross));
                    areas_.push_back(Length(cross) * 0.5f);
                    total += Distance(positions_[a], positions_[b]) + Distance(positions_[b], positions_[c])
                        + Distance(positions_[c], positions_[a]);
                    for (const uint32_t point : triangles_[t]) {
                        pointTriangles_[point].push_back(t);
                    }
                }
                averageEdge_ = total / (3.0f * static_cast<float>(triangles_.size()));
            }

            void CollectEdges()
            {
                std::unordered_map<uint64_t, uint32_t> indices;
                indices.reserve(triangles_.size() * 2);
                for (uint32_t t = 0; t < uint32_t(triangles_.size()); ++t) {
                    for (size_t i = 0; i < 3; ++i) {
                        const uint32_t a = (std::min)(triangles_[t][i], triangles_[t][(i + 1) % 3]);
                        const uint32_t b = (std::max)(triangles_[t][i], triangles_[t][(i + 1) % 3]);
                        const auto [it, inserted] = indices.try_emplace((uint64_t(a) << 32) | b, uint32_t(edges_.size()));
                        if (inserted) {
                            edges_.push_back({ a, b, {} });
                        }
                        edges_[it->second].triangles.push_back(t);
                    }
                }
            }

            /// @brief 三角形の裏側の近くにある、背中合わせの三角形（無ければ kNone）
            uint32_t FindOpposite(uint32_t triangle, const ClothPointGrid& grid, float range) const
            {
                const auto& [a, b, c] = triangles_[triangle];
                const Vector3 center = (positions_[a] + positions_[b] + positions_[c]) / 3.0f;
                const Vector3& normal = normals_[triangle];
                uint32_t best = kNone;
                float bestDepth = layerLimit_;
                grid.ForEachWithin(center - normal * (layerLimit_ * 0.5f), range, [&](uint32_t point, float) {
                    const Vector3 offset = positions_[point] - center;
                    const float depth = -Dot(offset, normal);
                    if (depth <= 0.0f || depth >= bestDepth || Length(offset + normal * depth) > averageEdge_) {
                        return;
                    }
                    for (const uint32_t other : pointTriangles_[point]) {
                        if (Dot(normals_[other], normal) < kOppositeCos) {
                            best = other;
                            bestDepth = depth;
                            return;
                        }
                    }
                });
                return best;
            }

            /// @brief 厚みのある布の、省く方の面を決める
            /// @details となりの三角形は同じ側、背中合わせの三角形は反対の側に分け、つながった形ごとに狭い側を省く。
            ///          向きのはっきりした関係から順に使い、先に決まった分と食い違う関係は使わない。
            void FindInnerLayer()
            {
                struct Relation {
                    float strength = 0.0f; ///< 向きのそろい方（1 で、ちょうど同じ向きか、ちょうど反対の向き）
                    uint32_t a = 0;
                    uint32_t b = 0;
                    bool isOpposite = false;
                };

                isInner_.assign(triangles_.size(), false);
                const float range = std::hypot(averageEdge_, layerLimit_ * 0.5f);
                ClothPointGrid grid(range * 2.0f);
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    grid.Add(i, positions_[i]);
                }
                std::vector<Relation> relations;
                for (uint32_t t = 0; t < uint32_t(triangles_.size()); ++t) {
                    if (const uint32_t other = FindOpposite(t, grid, range); other != kNone) {
                        relations.push_back({ -Dot(normals_[t], normals_[other]), t, other, true });
                    }
                }
                if (relations.empty()) {
                    return;
                }
                for (const Edge& edge : edges_) {
                    for (size_t i = 1; i < edge.triangles.size(); ++i) {
                        const uint32_t a = edge.triangles[0];
                        const uint32_t b = edge.triangles[i];
                        if (const float cosine = Dot(normals_[a], normals_[b]); cosine > kFoldedCos) {
                            relations.push_back({ cosine, a, b, false });
                        }
                    }
                }
                std::stable_sort(relations.begin(), relations.end(),
                    [](const Relation& l, const Relation& r) { return l.strength > r.strength; });
                SidedSets layers(triangles_.size());
                for (const Relation& relation : relations) {
                    layers.Unite(relation.a, relation.b, relation.isOpposite);
                }

                std::vector<std::array<float, 2>> areas(triangles_.size()); // 組の番号ごとの、側ごとの面積
                for (uint32_t t = 0; t < uint32_t(triangles_.size()); ++t) {
                    const SidedSets::Place place = layers.Find(t);
                    areas[place.set][place.side] += areas_[t];
                }
                for (uint32_t t = 0; t < uint32_t(triangles_.size()); ++t) {
                    const SidedSets::Place place = layers.Find(t);
                    const float own = areas[place.set][place.side];
                    const float other = areas[place.set][1 - place.side];
                    isInner_[t] = own < other || (own == other && place.side == 1);
                }
            }

            /// @brief 残した三角形の辺で、点をつなぐ
            void BuildGraph()
            {
                graph_.resize(positions_.size());
                boundary_.resize(positions_.size());
                pointAreas_.assign(positions_.size(), 0.0f);
                for (const Edge& edge : edges_) {
                    const auto count = std::count_if(edge.triangles.begin(), edge.triangles.end(),
                        [this](uint32_t triangle) { return !isInner_[triangle]; });
                    if (count == 0) {
                        continue;
                    }
                    const float length = Distance(positions_[edge.a], positions_[edge.b]);
                    for (auto* const graph : { &graph_, &boundary_ }) {
                        if (graph == &graph_ || count == 1) {
                            (*graph)[edge.a].push_back({ edge.b, length });
                            (*graph)[edge.b].push_back({ edge.a, length });
                        }
                    }
                }
                for (size_t t = 0; t < triangles_.size(); ++t) {
                    if (!isInner_[t]) {
                        for (const uint32_t point : triangles_[t]) {
                            pointAreas_[point] += areas_[t] / 3.0f;
                        }
                    }
                }
                distances_.assign(positions_.size(), kUnreached);
                owners_.assign(positions_.size(), kNone);
                isOnBoundary_.assign(positions_.size(), false);
            }

            /// @brief 小さな穴や切れ端の縁を、縁でなくする
            void DropSmallLoops()
            {
                std::vector<bool> isVisited(positions_.size(), false);
                for (uint32_t start = 0; start < uint32_t(positions_.size()); ++start) {
                    if (isVisited[start] || boundary_[start].empty()) {
                        continue;
                    }
                    std::vector<uint32_t> loop{ start };
                    isVisited[start] = true;
                    float length = 0.0f;
                    bool hasSeam = false;
                    for (size_t i = 0; i < loop.size(); ++i) {
                        hasSeam = hasSeam || isSeam_[loop[i]];
                        for (const Neighbor& next : boundary_[loop[i]]) {
                            length += next.length * 0.5f;
                            if (!isVisited[next.point]) {
                                isVisited[next.point] = true;
                                loop.push_back(next.point);
                            }
                        }
                    }
                    if (length < spacing_ * kSmallLoopRatio && !hasSeam) {
                        for (const uint32_t point : loop) {
                            boundary_[point].clear();
                        }
                    }
                }
            }

            /// @brief 縁の上で、必ず点を置く所を選ぶ（分かれ目・布でない部分とつながる所の端・折れた角）
            std::vector<bool> FindCorners() const
            {
                std::vector<bool> corners(positions_.size(), false);
                std::vector<uint32_t> bends;
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    const std::vector<Neighbor>& next = boundary_[i];
                    if (next.empty()) {
                        continue;
                    }
                    const bool isSeamEnd = isSeam_[i]
                        && std::any_of(next.begin(), next.end(), [this](const Neighbor& n) { return !isSeam_[n.point]; });
                    if (next.size() != 2 || isSeamEnd) {
                        corners[i] = true;
                    } else if (Dot(Normalize(positions_[i] - positions_[next[0].point]),
                                   Normalize(positions_[next[1].point] - positions_[i])) < kCornerCos) {
                        bends.push_back(i);
                    }
                }
                for (const uint32_t bend : bends) {
                    corners[bend] = !HasCornerWithin(corners, bend, spacing_ * kCornerRatio);
                }
                return corners;
            }

            /// @brief 縁に沿って range までの所に角があるか
            bool HasCornerWithin(const std::vector<bool>& corners, uint32_t start, float range) const
            {
                for (const Neighbor& first : boundary_[start]) {
                    uint32_t previous = start;
                    Neighbor current = first;
                    float distance = first.length;
                    while (distance <= range && current.point != start) {
                        if (corners[current.point]) {
                            return true;
                        }
                        const std::vector<Neighbor>& next = boundary_[current.point];
                        const uint32_t from = std::exchange(previous, current.point);
                        current = (next[0].point == from) ? next[1] : next[0];
                        distance += current.length;
                    }
                }
                return false;
            }

            /// @brief 縁を角で区切った道ごとに、等しい間隔で点を選ぶ
            void SampleBoundary()
            {
                DropSmallLoops();
                const std::vector<bool> corners = FindCorners();
                std::unordered_set<uint64_t> used;
                const auto use = [&used](uint32_t a, uint32_t b) {
                    return used.insert((uint64_t((std::min)(a, b)) << 32) | (std::max)(a, b)).second;
                };
                const auto walk = [&](uint32_t start, uint32_t second) {
                    std::vector<uint32_t> path{ start, second };
                    while (!corners[path.back()] && path.back() != start) {
                        const std::vector<Neighbor>& next = boundary_[path.back()];
                        const uint32_t to = (next[0].point == path[path.size() - 2]) ? next[1].point : next[0].point;
                        use(path.back(), to);
                        path.push_back(to);
                    }
                    SamplePath(path);
                };
                // 角から始まる道を先に、残った輪を後に回る
                for (const bool fromCorner : { true, false }) {
                    for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                        if (corners[i] != fromCorner) {
                            continue;
                        }
                        for (const Neighbor& next : boundary_[i]) {
                            if (use(i, next.point)) {
                                walk(i, next.point);
                            }
                        }
                    }
                }
            }

            /// @brief 道の両端と、その間を等分した所の点を選び、道の上の点の受け持ちを決める
            void SamplePath(const std::vector<uint32_t>& path)
            {
                std::vector<float> lengths(path.size(), 0.0f);
                for (size_t i = 1; i < path.size(); ++i) {
                    lengths[i] = lengths[i - 1] + Distance(positions_[path[i - 1]], positions_[path[i]]);
                }
                const bool isLoop = path.front() == path.back();
                const int count = (std::max)(static_cast<int>(std::lround(lengths.back() / spacing_)), isLoop ? 3 : 1);
                std::vector<size_t> chosen{ 0 };
                for (int k = 1; k < count; ++k) {
                    const float goal = lengths.back() * static_cast<float>(k) / static_cast<float>(count);
                    size_t index = size_t(std::lower_bound(lengths.begin(), lengths.end(), goal) - lengths.begin());
                    if (index > 0 && goal - lengths[index - 1] < lengths[index] - goal) {
                        --index;
                    }
                    if (index > chosen.back() && index + 1 < path.size()) {
                        chosen.push_back(index);
                    }
                }
                chosen.push_back(path.size() - 1);

                size_t next = 1;
                for (size_t i = 0; i < path.size(); ++i) {
                    while (next + 1 < chosen.size() && chosen[next] < i) {
                        ++next;
                    }
                    const float before = lengths[i] - lengths[chosen[next - 1]];
                    const float after = lengths[chosen[next]] - lengths[i];
                    const float distance = (std::min)(before, after);
                    if (distance < distances_[path[i]]) {
                        distances_[path[i]] = distance;
                        owners_[path[i]] = path[before <= after ? chosen[next - 1] : chosen[next]];
                    }
                    isOnBoundary_[path[i]] = true;
                }
            }

            /// @brief 受け持ちの決まった点から、近くなる所だけ、面に沿って受け持ちを広げる（縁の上は変えない）
            void Propagate(const std::vector<uint32_t>& seeds)
            {
                using Entry = std::pair<float, uint32_t>;
                std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
                for (const uint32_t seed : seeds) {
                    queue.emplace(distances_[seed], seed);
                }
                while (!queue.empty()) {
                    const auto [distance, from] = queue.top();
                    queue.pop();
                    if (distance > distances_[from]) {
                        continue;
                    }
                    for (const Neighbor& next : graph_[from]) {
                        const float length = distance + next.length;
                        if (!isOnBoundary_[next.point] && length < distances_[next.point]) {
                            distances_[next.point] = length;
                            owners_[next.point] = owners_[from];
                            queue.emplace(length, next.point);
                        }
                    }
                }
            }

            /// @brief 選んだ点からいちばん遠い所へ、間隔が詰まるまで点を足す
            void SampleInterior()
            {
                const auto isNearer = [](const std::pair<float, uint32_t>& l, const std::pair<float, uint32_t>& r) {
                    return l.first != r.first ? l.first < r.first : l.second > r.second;
                };
                std::priority_queue<std::pair<float, uint32_t>, std::vector<std::pair<float, uint32_t>>, decltype(isNearer)>
                    farthest(isNearer);
                std::vector<uint32_t> seeds;
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    if (isOnBoundary_[i]) {
                        seeds.push_back(i);
                    }
                }
                Propagate(seeds);
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    if (!isOnBoundary_[i] && !graph_[i].empty()) {
                        farthest.emplace(distances_[i], i);
                    }
                }
                while (!farthest.empty()) {
                    const auto [distance, point] = farthest.top();
                    farthest.pop();
                    if (distance <= spacing_ * kInteriorRatio) {
                        break;
                    }
                    if (distances_[point] < distance) {
                        farthest.emplace(distances_[point], point);
                        continue;
                    }
                    interiors_.push_back(point);
                    distances_[point] = 0.0f;
                    owners_[point] = point;
                    Propagate({ point });
                }
            }

            /// @brief 面の中の選んだ点を、受け持つ範囲の真ん中へ寄せて、受け持ちを決め直す
            void Relax()
            {
                std::unordered_map<uint32_t, size_t> indices;
                for (size_t i = 0; i < interiors_.size(); ++i) {
                    indices.emplace(interiors_[i], i);
                }
                std::vector<Vector3> centers(interiors_.size());
                std::vector<float> areas(interiors_.size(), 0.0f);
                const auto forEachOwned = [&](const auto& fn) {
                    for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                        if (const auto it = indices.find(owners_[i]); it != indices.end()) {
                            fn(i, it->second);
                        }
                    }
                };
                forEachOwned([&](uint32_t point, size_t index) {
                    centers[index] += positions_[point] * pointAreas_[point];
                    areas[index] += pointAreas_[point];
                });
                std::vector<float> nearest(interiors_.size(), kUnreached);
                forEachOwned([&](uint32_t point, size_t index) {
                    if (areas[index] <= 0.0f) {
                        return;
                    }
                    const float distance = Distance(positions_[point], centers[index] / areas[index]);
                    if (distance < nearest[index]) {
                        nearest[index] = distance;
                        interiors_[index] = point;
                    }
                });

                std::vector<uint32_t> seeds = interiors_;
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    if (isOnBoundary_[i]) {
                        seeds.push_back(i);
                    } else {
                        distances_[i] = kUnreached;
                        owners_[i] = kNone;
                    }
                }
                for (const uint32_t point : interiors_) {
                    distances_[point] = 0.0f;
                    owners_[point] = point;
                }
                Propagate(seeds);
            }

            /// @brief 省いた面の点を、いちばん近い残した面の点と同じ受け持ちにする
            void AttachInnerPoints()
            {
                const float range = layerLimit_ * 1.5f + averageEdge_;
                ClothPointGrid grid(range * 2.0f);
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    if (!graph_[i].empty()) {
                        grid.Add(i, positions_[i]);
                    }
                }
                std::vector<uint32_t> rest;
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    if (!graph_[i].empty() || pointTriangles_[i].empty()) {
                        continue;
                    }
                    float nearest = kUnreached;
                    grid.ForEachWithin(positions_[i], range, [&](uint32_t point, float distance) {
                        if (distance < nearest) {
                            nearest = distance;
                            owners_[i] = owners_[point];
                        }
                    });
                    if (owners_[i] == kNone) {
                        rest.push_back(i);
                    } else {
                        layerDepth_ = (std::max)(layerDepth_, (std::min)(nearest, layerLimit_));
                    }
                }
                // 近くに残した面が無ければ、となりの点に合わせる
                for (bool isChanged = true; isChanged && !rest.empty();) {
                    isChanged = false;
                    for (const uint32_t point : rest) {
                        for (const uint32_t triangle : pointTriangles_[point]) {
                            for (const uint32_t corner : triangles_[triangle]) {
                                if (owners_[point] == kNone && owners_[corner] != kNone) {
                                    owners_[point] = owners_[corner];
                                    isChanged = true;
                                }
                            }
                        }
                    }
                }
            }

            /// @brief 3 つの点の受け持ちが違う三角形から、粗い三角形を作る
            ClothCoarsening Assemble() const
            {
                struct Candidate {
                    Corners corners{};
                    float facing = 0.0f; ///< corners の巻き順と同じ向きの面積から、逆向きの面積を引いた値
                };
                std::vector<Candidate> candidates;
                std::unordered_map<ClothCell, size_t, ClothCellHash> indices;
                for (size_t t = 0; t < triangles_.size(); ++t) {
                    const Corners corners{ owners_[triangles_[t][0]], owners_[triangles_[t][1]], owners_[triangles_[t][2]] };
                    const auto& [a, b, c] = corners;
                    if (isInner_[t] || a == b || b == c || c == a || a == kNone || b == kNone || c == kNone) {
                        continue;
                    }
                    Corners sorted = corners;
                    std::sort(sorted.begin(), sorted.end());
                    const auto [it, inserted] = indices.try_emplace(ClothCell{ sorted[0], sorted[1], sorted[2] }, candidates.size());
                    if (inserted) {
                        candidates.push_back({ corners, 0.0f });
                    }
                    Candidate& candidate = candidates[it->second];
                    const auto first = std::find(candidate.corners.begin(), candidate.corners.end(), a) - candidate.corners.begin();
                    candidate.facing += (candidate.corners[size_t(first + 1) % 3] == b) ? areas_[t] : -areas_[t];
                }

                ClothCoarsening result;
                result.layerDepth = layerDepth_;
                std::vector<uint32_t> numbers(positions_.size(), kNone);
                std::vector<const Candidate*> kept;
                for (const Candidate& candidate : candidates) {
                    const auto& [a, b, c] = candidate.corners;
                    const Vector3 cross = Cross(positions_[b] - positions_[a], positions_[c] - positions_[a]);
                    if (Length(cross) <= spacing_ * spacing_ * 1.0e-6f) {
                        continue;
                    }
                    kept.push_back(&candidate);
                    numbers[a] = numbers[b] = numbers[c] = 0;
                }
                for (uint32_t i = 0; i < uint32_t(positions_.size()); ++i) {
                    if (numbers[i] != kNone) {
                        numbers[i] = uint32_t(result.sources.size());
                        result.sources.push_back(i);
                    }
                }
                if (kept.empty()) {
                    return result;
                }
                for (const Candidate* candidate : kept) {
                    auto [a, b, c] = candidate->corners;
                    if (candidate->facing < 0.0f) {
                        std::swap(b, c);
                    }
                    result.triangles.push_back({ numbers[a], numbers[b], numbers[c] });
                }

                // 面にならなかった小さな切れ端は、いちばん近い粗い点に付ける
                std::unordered_map<uint32_t, uint32_t> replacements;
                result.owners.resize(positions_.size(), 0);
                result.areas.assign(result.sources.size(), 0.0f);
                for (size_t i = 0; i < positions_.size(); ++i) {
                    const uint32_t owner = (owners_[i] != kNone) ? owners_[i] : uint32_t(i);
                    uint32_t number = numbers[owner];
                    if (number == kNone) {
                        const auto [it, inserted] = replacements.try_emplace(owner, 0);
                        if (inserted) {
                            const auto nearest = std::min_element(result.sources.begin(), result.sources.end(),
                                [this, owner](uint32_t l, uint32_t r) {
                                    return Distance(positions_[l], positions_[owner]) < Distance(positions_[r], positions_[owner]);
                                });
                            it->second = uint32_t(nearest - result.sources.begin());
                        }
                        number = it->second;
                    }
                    result.owners[i] = number;
                    result.areas[number] += pointAreas_[i];
                }
                return result;
            }

            std::span<const Vector3> positions_;
            std::span<const Corners> triangles_;
            const std::vector<bool>& isSeam_;
            float spacing_ = 0.0f;
            float layerLimit_ = 0.0f; ///< 厚みとみなす、背中合わせの面の距離の上限 [m]
            float averageEdge_ = 0.0f;

            std::vector<Vector3> normals_;                      ///< 三角形ごと
            std::vector<float> areas_;                          ///< 三角形ごと
            std::vector<std::vector<uint32_t>> pointTriangles_; ///< 点ごとの、まわりの三角形
            std::vector<Edge> edges_;
            std::vector<bool> isInner_;                         ///< 三角形ごとの、厚みをまとめるために省いたか
            float layerDepth_ = 0.0f;
            std::vector<std::vector<Neighbor>> graph_;          ///< 点ごとの、残した面の辺でつながる点
            std::vector<std::vector<Neighbor>> boundary_;       ///< 点ごとの、縁の辺でつながる点
            std::vector<float> pointAreas_;

            std::vector<float> distances_;                      ///< 受け持つ点までの、面に沿った距離
            std::vector<uint32_t> owners_;                      ///< 受け持つ点
            std::vector<bool> isOnBoundary_;
            std::vector<uint32_t> interiors_;                   ///< 面の中で選んだ点
        };
    }

    std::optional<ClothCoarsening> CoarsenCloth(std::span<const Vector3> positions,
        std::span<const std::array<uint32_t, 3>> triangles, const std::vector<bool>& isSeam, float spacing)
    {
        if (triangles.empty() || spacing <= 0.0f) {
            return std::nullopt;
        }
        for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
            ClothCoarsening result = Coarsener(positions, triangles, isSeam, spacing).Run();
            if (!result.triangles.empty()) {
                return result;
            }
            spacing *= 0.5f;
        }
        return std::nullopt;
    }
}
