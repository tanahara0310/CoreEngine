#pragma once

#include "RemoteCommands.h"

#include <format>
#include <string>
#include <utility>
#include <vector>

/// @file
/// @brief 命令の実装で使う道具（引数の読み方・数の書き方）と、RemoteCommands.cpp の外にある命令

namespace CoreEngine
{
    class GameObjectManager;
}

namespace CoreEngine::Editor
{
    /// @brief 命令の引数を読む（型が違えば最初の理由を覚える）
    class RemoteArguments
    {
    public:
        explicit RemoteArguments(const nlohmann::json& arguments) : json_(arguments) {}

        const nlohmann::json* Find(const char* key) const
        {
            if (!json_.is_object()) {
                return nullptr;
            }
            const auto it = json_.find(key);
            return (it == json_.end() || it->is_null()) ? nullptr : &*it;
        }

        std::string String(const char* key, std::string fallback = {})
        {
            const nlohmann::json* const node = Find(key);
            if (!node) {
                return fallback;
            }
            if (!node->is_string()) {
                SetError(std::format("引数 {} は文字列で渡してください", key));
                return fallback;
            }
            return node->get<std::string>();
        }

        std::string RequiredString(const char* key)
        {
            if (!Find(key)) {
                SetError(std::format("引数 {} がありません", key));
                return {};
            }
            return String(key);
        }

        bool Bool(const char* key, bool fallback)
        {
            const nlohmann::json* const node = Find(key);
            if (!node) {
                return fallback;
            }
            if (!node->is_boolean()) {
                SetError(std::format("引数 {} は true か false で渡してください", key));
                return fallback;
            }
            return node->get<bool>();
        }

        double Number(const char* key, double fallback)
        {
            const nlohmann::json* const node = Find(key);
            if (!node) {
                return fallback;
            }
            if (!node->is_number()) {
                SetError(std::format("引数 {} は数で渡してください", key));
                return fallback;
            }
            return node->get<double>();
        }

        std::vector<std::string> StringList(const char* key)
        {
            std::vector<std::string> list;
            const nlohmann::json* const node = Find(key);
            if (!node) {
                return list;
            }
            if (node->is_string()) {
                list.push_back(node->get<std::string>());
                return list;
            }
            if (!node->is_array()) {
                SetError(std::format("引数 {} は文字列の配列で渡してください", key));
                return list;
            }
            for (const nlohmann::json& item : *node) {
                if (!item.is_string()) {
                    SetError(std::format("引数 {} は文字列の配列で渡してください", key));
                    return {};
                }
                list.push_back(item.get<std::string>());
            }
            return list;
        }

        bool HasError() const { return !error_.empty(); }
        const std::string& Error() const { return error_; }

    private:
        void SetError(std::string message)
        {
            if (error_.empty()) {
                error_ = std::move(message);
            }
        }

        const nlohmann::json& json_;
        std::string error_;
    };

    /// @brief float を、float として読み戻せるいちばん短い 10 進の値にする（0.05f を 0.05 と書く）
    double ShortestDouble(float value);

    /// @brief JSON の中の数のうち、float に収まるものを `ShortestDouble` の値にする
    void ShortenFloats(nlohmann::json& value);

    /// @brief 今のシーンのオブジェクトの管理
    /// @param error 使えないときの理由を受け取る
    /// @return 読み込み中かシーンが無ければ nullptr
    GameObjectManager* FindRemoteObjectManager(const RemoteCommandContext& context, std::string& error);

    // ── RemoteCommands.cpp の外にある命令 ────────────────────

    RemoteOutcome RunInputAction(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunInputKey(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunInputClear(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunCapture(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunObjectFind(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunObjectGet(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunClothStats(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunScriptCall(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunUiItems(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunUiClick(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunUiDrag(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunUiHover(RemoteCommandContext& context, const nlohmann::json& arguments);
    RemoteOutcome RunUiType(RemoteCommandContext& context, const nlohmann::json& arguments);
}
