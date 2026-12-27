#include "pch.h"
#include "ClothPaint.h"

#include "Utility/String/Base64.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kMinKey = "min";
        constexpr const char* kMaxKey = "max";
        constexpr const char* kPointsKey = "points";
        constexpr float kLastCell = 65535.0f;
        constexpr float kLastRatio = 255.0f;
        /// 保存する 1 点のバイト数（X・Y・Z のマスを 2 バイトずつと、割合を 1 バイト）
        constexpr size_t kPointBytes = 7;
    }

    ClothPaint::ClothPaint(std::span<const Vector3> positions, std::span<const float> ratios)
    {
        if (positions.empty()) {
            return;
        }
        min_ = max_ = positions[0];
        for (const Vector3& p : positions) {
            min_ = { (std::min)(min_.x, p.x), (std::min)(min_.y, p.y), (std::min)(min_.z, p.z) };
            max_ = { (std::max)(max_.x, p.x), (std::max)(max_.y, p.y), (std::max)(max_.z, p.z) };
        }
        for (size_t i = 0; i < positions.size(); ++i) {
            AddPoint(ToCell(positions[i]),
                static_cast<uint8_t>(std::lround(std::clamp(ratios[i], 0.0f, 1.0f) * kLastRatio)));
        }
    }

    float ClothPaint::Sample(const Vector3& position) const
    {
        if (cells_.empty()) {
            return 1.0f;
        }
        const Cell cell = ToCell(position);
        if (const auto it = indices_.find(ToKey(cell)); it != indices_.end()) {
            return ratios_[it->second] / kLastRatio;
        }

        const Vector3 size = max_ - min_;
        float nearestDistance = (std::numeric_limits<float>::max)();
        size_t nearest = 0;
        for (size_t i = 0; i < cells_.size(); ++i) {
            const Vector3 offset{ size.x * (float(cells_[i][0]) - float(cell[0])),
                size.y * (float(cells_[i][1]) - float(cell[1])), size.z * (float(cells_[i][2]) - float(cell[2])) };
            const float distance = Dot(offset, offset);
            if (distance < nearestDistance) {
                nearestDistance = distance;
                nearest = i;
            }
        }
        return ratios_[nearest] / kLastRatio;
    }

    json ClothPaint::ToJson() const
    {
        std::vector<uint8_t> bytes;
        bytes.reserve(cells_.size() * kPointBytes);
        for (size_t i = 0; i < cells_.size(); ++i) {
            for (const uint16_t axis : cells_[i]) {
                bytes.push_back(static_cast<uint8_t>(axis & 0xffu));
                bytes.push_back(static_cast<uint8_t>(axis >> 8));
            }
            bytes.push_back(ratios_[i]);
        }
        return {
            { kMinKey, JsonManager::Vector3ToJson(min_) },
            { kMaxKey, JsonManager::Vector3ToJson(max_) },
            { kPointsKey, EncodeBase64(bytes) },
        };
    }

    std::shared_ptr<const ClothPaint> ClothPaint::FromJson(const json& node)
    {
        const std::optional<std::vector<uint8_t>> bytes =
            DecodeBase64(JsonManager::SafeGet(node, kPointsKey, std::string()));
        if (!bytes || bytes->empty() || bytes->size() % kPointBytes != 0) {
            return nullptr;
        }
        std::shared_ptr<ClothPaint> paint(new ClothPaint());
        paint->min_ = JsonManager::SafeGetVector3(node, kMinKey);
        paint->max_ = JsonManager::SafeGetVector3(node, kMaxKey);
        for (size_t i = 0; i < bytes->size(); i += kPointBytes) {
            const uint8_t* const point = bytes->data() + i;
            Cell cell{};
            for (size_t axis = 0; axis < cell.size(); ++axis) {
                cell[axis] = static_cast<uint16_t>(point[axis * 2] | (point[axis * 2 + 1] << 8));
            }
            paint->AddPoint(cell, point[kPointBytes - 1]);
        }
        return paint;
    }

    void ClothPaint::AddPoint(const Cell& cell, uint8_t ratio)
    {
        if (indices_.try_emplace(ToKey(cell), static_cast<uint32_t>(cells_.size())).second) {
            cells_.push_back(cell);
            ratios_.push_back(ratio);
        }
    }

    ClothPaint::Cell ClothPaint::ToCell(const Vector3& position) const
    {
        const auto divide = [](float value, float low, float high) {
            return static_cast<uint16_t>(
                (high > low) ? std::lround(std::clamp((value - low) / (high - low), 0.0f, 1.0f) * kLastCell) : 0);
        };
        return { divide(position.x, min_.x, max_.x), divide(position.y, min_.y, max_.y), divide(position.z, min_.z, max_.z) };
    }

    uint64_t ClothPaint::ToKey(const Cell& cell)
    {
        return uint64_t(cell[0]) | (uint64_t(cell[1]) << 16) | (uint64_t(cell[2]) << 32);
    }
}
