#include "pch.h"
#include "Particle/Core/ParticleCurve.h"
#include "Math/Curve/KeyCurve.h"
#include "Utility/Enum/EnumNames.h"
#include "Utility/JsonManager/JsonManager.h"
#include <algorithm>

namespace CoreEngine
{
    namespace
    {
        /// @brief 曲線の値（点が無ければ 0）
        float EvaluateKeys(const std::vector<Vector2>& keys, float t)
        {
            return KeyCurve::Evaluate(keys.data(), keys.size(), t);
        }

        Vector4 Lerp4(const Vector4& a, const Vector4& b, float t)
        {
            return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t };
        }

        /// @brief 曲線の点を [x, y] の配列にする
        json KeysToJson(const std::vector<Vector2>& keys)
        {
            json out = json::array();
            for (const Vector2& key : keys) {
                out.push_back(json::array({ key.x, key.y }));
            }
            return out;
        }

        /// @brief [x, y] の配列から曲線の点を読む（読めない点は飛ばす）
        void KeysFromJson(const json& in, std::vector<Vector2>& keys)
        {
            if (!in.is_array()) {
                return;
            }
            std::vector<Vector2> read;
            for (const json& key : in) {
                if (key.is_array() && key.size() >= 2 && key[0].is_number() && key[1].is_number()) {
                    read.push_back({ key[0].get<float>(), key[1].get<float>() });
                }
            }
            if (!read.empty()) {
                std::stable_sort(read.begin(), read.end(), [](const Vector2& a, const Vector2& b) { return a.x < b.x; });
                keys = std::move(read);
            }
        }
    }

    // ===== ParticleValue =====

    ParticleValue ParticleValue::MakeConstant(float value)
    {
        ParticleValue result;
        result.mode = ParticleValueMode::Constant;
        result.constant = value;
        result.constantMax = value;
        return result;
    }

    ParticleValue ParticleValue::MakeBetween(float a, float b)
    {
        ParticleValue result;
        result.mode = ParticleValueMode::RandomBetweenConstants;
        result.constant = a;
        result.constantMax = b;
        return result;
    }

    ParticleValue ParticleValue::MakeCurve(std::vector<Vector2> keys, float multiplier)
    {
        ParticleValue result;
        result.mode = ParticleValueMode::Curve;
        result.multiplier = multiplier;
        result.curveMax = keys;
        result.curve = std::move(keys);
        return result;
    }

    float ParticleValue::EvaluateMin(float t) const
    {
        switch (mode) {
        case ParticleValueMode::RandomBetweenConstants:
        case ParticleValueMode::Constant:
            return constant;
        case ParticleValueMode::Curve:
        case ParticleValueMode::RandomBetweenCurves:
            return EvaluateKeys(curve, t) * multiplier;
        }
        return constant;
    }

    float ParticleValue::EvaluateMax(float t) const
    {
        switch (mode) {
        case ParticleValueMode::Constant:
            return constant;
        case ParticleValueMode::RandomBetweenConstants:
            return constantMax;
        case ParticleValueMode::Curve:
            return EvaluateKeys(curve, t) * multiplier;
        case ParticleValueMode::RandomBetweenCurves:
            return EvaluateKeys(curveMax, t) * multiplier;
        }
        return constant;
    }

    float ParticleValue::Evaluate(float t, float random01) const
    {
        const float a = EvaluateMin(t);
        return UsesRandom() ? a + (EvaluateMax(t) - a) * random01 : a;
    }

    bool ParticleValue::UsesRandom() const
    {
        return mode == ParticleValueMode::RandomBetweenConstants || mode == ParticleValueMode::RandomBetweenCurves;
    }

    bool ParticleValue::UsesCurve() const
    {
        return mode == ParticleValueMode::Curve || mode == ParticleValueMode::RandomBetweenCurves;
    }

    bool ParticleValue::operator==(const ParticleValue& other) const
    {
        return mode == other.mode && constant == other.constant && constantMax == other.constantMax
            && multiplier == other.multiplier && curve == other.curve && curveMax == other.curveMax;
    }

    // ===== ParticleGradient =====

    ParticleGradient ParticleGradient::MakeSolid(const Vector4& color)
    {
        ParticleGradient result;
        result.colorKeys = { { 0.0f, { color.x, color.y, color.z } }, { 1.0f, { color.x, color.y, color.z } } };
        result.alphaKeys = { { 0.0f, color.w }, { 1.0f, color.w } };
        return result;
    }

    ParticleGradient ParticleGradient::MakeTwoColors(const Vector4& from, const Vector4& to)
    {
        ParticleGradient result;
        result.colorKeys = { { 0.0f, { from.x, from.y, from.z } }, { 1.0f, { to.x, to.y, to.z } } };
        result.alphaKeys = { { 0.0f, from.w }, { 1.0f, to.w } };
        return result;
    }

    Vector4 ParticleGradient::Evaluate(float t) const
    {
        Vector3 rgb = { 1.0f, 1.0f, 1.0f };
        if (!colorKeys.empty()) {
            if (t <= colorKeys.front().time) {
                rgb = colorKeys.front().color;
            } else if (t >= colorKeys.back().time) {
                rgb = colorKeys.back().color;
            } else {
                for (size_t i = 0; i + 1 < colorKeys.size(); ++i) {
                    const ParticleGradientColorKey& a = colorKeys[i];
                    const ParticleGradientColorKey& b = colorKeys[i + 1];
                    if (t <= b.time) {
                        const float span = b.time - a.time;
                        const float f = span > 0.0f ? (t - a.time) / span : 1.0f;
                        rgb = { a.color.x + (b.color.x - a.color.x) * f,
                                a.color.y + (b.color.y - a.color.y) * f,
                                a.color.z + (b.color.z - a.color.z) * f };
                        break;
                    }
                }
            }
        }
        float alpha = 1.0f;
        if (!alphaKeys.empty()) {
            if (t <= alphaKeys.front().time) {
                alpha = alphaKeys.front().alpha;
            } else if (t >= alphaKeys.back().time) {
                alpha = alphaKeys.back().alpha;
            } else {
                for (size_t i = 0; i + 1 < alphaKeys.size(); ++i) {
                    const ParticleGradientAlphaKey& a = alphaKeys[i];
                    const ParticleGradientAlphaKey& b = alphaKeys[i + 1];
                    if (t <= b.time) {
                        const float span = b.time - a.time;
                        const float f = span > 0.0f ? (t - a.time) / span : 1.0f;
                        alpha = a.alpha + (b.alpha - a.alpha) * f;
                        break;
                    }
                }
            }
        }
        return { rgb.x, rgb.y, rgb.z, alpha };
    }

    void ParticleGradient::SortKeys()
    {
        std::stable_sort(colorKeys.begin(), colorKeys.end(),
            [](const ParticleGradientColorKey& a, const ParticleGradientColorKey& b) { return a.time < b.time; });
        std::stable_sort(alphaKeys.begin(), alphaKeys.end(),
            [](const ParticleGradientAlphaKey& a, const ParticleGradientAlphaKey& b) { return a.time < b.time; });
    }

    // ===== ParticleColorValue =====

    ParticleColorValue ParticleColorValue::MakeColor(const Vector4& color)
    {
        ParticleColorValue result;
        result.mode = ParticleColorMode::Color;
        result.color = color;
        result.colorMax = color;
        return result;
    }

    ParticleColorValue ParticleColorValue::MakeGradient(ParticleGradient gradient)
    {
        ParticleColorValue result;
        result.mode = ParticleColorMode::Gradient;
        result.gradientMax = gradient;
        result.gradient = std::move(gradient);
        return result;
    }

    Vector4 ParticleColorValue::EvaluateMin(float t) const
    {
        switch (mode) {
        case ParticleColorMode::Color:
        case ParticleColorMode::RandomBetweenColors:
            return color;
        case ParticleColorMode::Gradient:
        case ParticleColorMode::RandomBetweenGradients:
            return gradient.Evaluate(t);
        }
        return color;
    }

    Vector4 ParticleColorValue::EvaluateMax(float t) const
    {
        switch (mode) {
        case ParticleColorMode::Color:
            return color;
        case ParticleColorMode::RandomBetweenColors:
            return colorMax;
        case ParticleColorMode::Gradient:
            return gradient.Evaluate(t);
        case ParticleColorMode::RandomBetweenGradients:
            return gradientMax.Evaluate(t);
        }
        return color;
    }

    Vector4 ParticleColorValue::Evaluate(float t, float random01) const
    {
        const Vector4 a = EvaluateMin(t);
        return UsesRandom() ? Lerp4(a, EvaluateMax(t), random01) : a;
    }

    bool ParticleColorValue::UsesRandom() const
    {
        return mode == ParticleColorMode::RandomBetweenColors || mode == ParticleColorMode::RandomBetweenGradients;
    }

    bool ParticleColorValue::operator==(const ParticleColorValue& other) const
    {
        return mode == other.mode && color == other.color && colorMax == other.colorMax
            && gradient == other.gradient && gradientMax == other.gradientMax;
    }

    // ===== JSON =====

    void to_json(nlohmann::json& out, const ParticleValue& value)
    {
        out = json::object();
        out["mode"] = static_cast<int>(value.mode);
        out["constant"] = value.constant;
        out["constantMax"] = value.constantMax;
        out["multiplier"] = value.multiplier;
        out["curve"] = KeysToJson(value.curve);
        out["curveMax"] = KeysToJson(value.curveMax);
    }

    void from_json(const nlohmann::json& in, ParticleValue& value)
    {
        if (in.is_number()) {
            value = ParticleValue::MakeConstant(in.get<float>());
            return;
        }
        if (!in.is_object()) {
            return;
        }
        value.mode = ToEnum(JsonManager::SafeGet(in, "mode", static_cast<int>(value.mode)),
            kParticleValueModeCount, ParticleValueMode::Constant);
        value.constant = JsonManager::SafeGet(in, "constant", value.constant);
        value.constantMax = JsonManager::SafeGet(in, "constantMax", value.constantMax);
        value.multiplier = JsonManager::SafeGet(in, "multiplier", value.multiplier);
        if (in.contains("curve")) {
            KeysFromJson(in["curve"], value.curve);
        }
        if (in.contains("curveMax")) {
            KeysFromJson(in["curveMax"], value.curveMax);
        }
    }

    void to_json(nlohmann::json& out, const ParticleGradient& value)
    {
        json colors = json::array();
        for (const ParticleGradientColorKey& key : value.colorKeys) {
            colors.push_back(json::array({ key.time, key.color.x, key.color.y, key.color.z }));
        }
        json alphas = json::array();
        for (const ParticleGradientAlphaKey& key : value.alphaKeys) {
            alphas.push_back(json::array({ key.time, key.alpha }));
        }
        out = json::object();
        out["colors"] = std::move(colors);
        out["alphas"] = std::move(alphas);
    }

    void from_json(const nlohmann::json& in, ParticleGradient& value)
    {
        if (!in.is_object()) {
            return;
        }
        if (in.contains("colors") && in["colors"].is_array()) {
            std::vector<ParticleGradientColorKey> keys;
            for (const json& key : in["colors"]) {
                if (key.is_array() && key.size() >= 4) {
                    keys.push_back({ key[0].get<float>(), { key[1].get<float>(), key[2].get<float>(), key[3].get<float>() } });
                }
            }
            if (!keys.empty()) {
                value.colorKeys = std::move(keys);
            }
        }
        if (in.contains("alphas") && in["alphas"].is_array()) {
            std::vector<ParticleGradientAlphaKey> keys;
            for (const json& key : in["alphas"]) {
                if (key.is_array() && key.size() >= 2) {
                    keys.push_back({ key[0].get<float>(), key[1].get<float>() });
                }
            }
            if (!keys.empty()) {
                value.alphaKeys = std::move(keys);
            }
        }
        value.SortKeys();
    }

    void to_json(nlohmann::json& out, const ParticleColorValue& value)
    {
        out = json::object();
        out["mode"] = static_cast<int>(value.mode);
        out["color"] = JsonManager::Vector4ToJson(value.color);
        out["colorMax"] = JsonManager::Vector4ToJson(value.colorMax);
        out["gradient"] = value.gradient;
        out["gradientMax"] = value.gradientMax;
    }

    void from_json(const nlohmann::json& in, ParticleColorValue& value)
    {
        if (in.is_array()) {
            value = ParticleColorValue::MakeColor(JsonManager::JsonToVector4(in));
            return;
        }
        if (!in.is_object()) {
            return;
        }
        value.mode = ToEnum(JsonManager::SafeGet(in, "mode", static_cast<int>(value.mode)),
            kParticleColorModeCount, ParticleColorMode::Color);
        value.color = JsonManager::SafeGetVector4(in, "color", value.color);
        value.colorMax = JsonManager::SafeGetVector4(in, "colorMax", value.colorMax);
        if (in.contains("gradient")) {
            from_json(in["gradient"], value.gradient);
        }
        if (in.contains("gradientMax")) {
            from_json(in["gradientMax"], value.gradientMax);
        }
    }
}
