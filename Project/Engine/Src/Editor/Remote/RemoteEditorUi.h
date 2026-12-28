#pragma once

#include <imgui.h>

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct ImGuiContext;
struct ImGuiContextHook;
struct ImGuiLastItemData;
struct ImRect;

/// @file
/// @brief エディタの画面（ImGui）に描いた部品を集め、マウスとキーの入力を差し込む

namespace CoreEngine::Editor
{
    /// @brief エディタの画面の部品を集め、入力を差し込む
    /// @details 部品は ImGui の試験の口（IMGUI_ENABLE_TEST_ENGINE）で、頼まれたフレームだけ集める。
    ///          入力は ImGui の入力の行列へフレームごとに積む。実カーソルと OS の入力は触らない。
    ///          座標は ImGui の座標（マルチビューポートではモニターの座標）。
    class RemoteEditorUi
    {
    public:
        /// @brief 描いた部品 1 つ
        struct Item
        {
            ImGuiID id = 0;
            std::string label;    ///< 見える名前（`##` より前）
            std::string name;     ///< ImGui に渡した名前のまま
            std::string window;   ///< 部品のあるいちばん外の窓の見える名前
            std::string windowName; ///< 部品のあるいちばん外の窓の名前のまま
            ImGuiID viewport = 0; ///< 部品のある窓のビューポート
            ImVec2 min{};
            ImVec2 max{};
            bool visible = false;  ///< 窓の切り抜きの中にあるか
            bool isWindow = false; ///< 窓そのものか
            int status = 0;        ///< ImGuiItemStatusFlags
        };

        /// @brief 1 フレームに差し込む入力
        struct Step
        {
            std::optional<ImVec2> mouse;  ///< マウスの位置（無ければ動かさない）
            bool leave = false;           ///< マウスを画面の外へ出す
            ImGuiID viewport = 0;         ///< マウスの乗っているビューポート
            int button = -1;              ///< 押すか離すボタン（-1 なら触らない）
            bool down = false;
            float wheel = 0.0f;           ///< 回すホイールの目盛り（奥へ回すと正）
            std::vector<std::pair<ImGuiKey, bool>> keys;
            std::string text;
        };

        RemoteEditorUi() = default;
        ~RemoteEditorUi();

        RemoteEditorUi(const RemoteEditorUi&) = delete;
        RemoteEditorUi& operator=(const RemoteEditorUi&) = delete;

        /// @brief 今の ImGui の文脈に口をつなぐ（つないであれば何もしない）
        /// @return 文脈が無ければ false
        bool Attach();

        /// @brief 口を外す
        void Detach();

        /// @brief 次のフレームで部品を集めるよう頼む
        /// @return 頼みの番号（FindItems に渡す）
        uint64_t RequestItems();

        /// @brief 頼んだ集めが終わっていれば部品の一覧を返す
        /// @return まだなら nullptr
        const std::vector<Item>* FindItems(uint64_t ticket) const;

        /// @brief 入力をフレームごとに積む（1 要素が 1 フレーム）
        /// @return 頼みの番号（IsDone に渡す）
        uint64_t Queue(std::vector<Step> steps);

        /// @brief 頼んだ入力を全部差し込み、そのフレームが終わったか
        bool IsDone(uint64_t ticket) const;

        /// @brief 積んだ入力を捨て、押したままのボタンとキーを離す
        void CancelAll();

        /// @brief 点の乗っているビューポート（無ければ 0）
        static ImGuiID FindViewportAt(const ImVec2& point);

        /// @brief 名前からキーを引く（ImGui のキーの名前。大文字小文字は見ない）
        /// @return 無ければ ImGuiKey_None
        static ImGuiKey FindKey(const std::string& name);

        // ── 試験の口から呼ばれる ──────────────────────────

        void OnItemAdd(ImGuiContext& context, ImGuiID id, const ImRect& rect, const ImGuiLastItemData* data);
        void OnItemInfo(ImGuiID id, const char* label, int flags);
        const char* FindLabel(ImGuiID id) const;

    private:
        static void OnNewFramePre(ImGuiContext* context, ImGuiContextHook* hook);
        static void OnEndFramePost(ImGuiContext* context, ImGuiContextHook* hook);
        static void OnShutdown(ImGuiContext* context, ImGuiContextHook* hook);

        void BeginFrame(ImGuiContext& context);
        void EndFrame(ImGuiContext& context);
        void Apply(ImGuiIO& io, const Step& step);

        /// @brief 積んだ入力 1 フレーム分と、その頼みの番号
        struct QueuedStep
        {
            Step step;
            uint64_t ticket = 0;
            bool last = false;
        };

        ImGuiContext* context_ = nullptr;
        std::vector<ImGuiID> hooks_;

        uint64_t requestedItems_ = 0;
        uint64_t collectingItems_ = 0;
        uint64_t collectedItems_ = 0;
        std::vector<Item> collecting_;
        std::unordered_map<ImGuiID, size_t> collectingIndex_;
        std::unordered_map<ImGuiID, std::pair<std::string, int>> earlyInfo_;
        std::vector<Item> items_;

        std::deque<QueuedStep> steps_;
        uint64_t queuedTicket_ = 0;
        uint64_t finishingTicket_ = 0;
        uint64_t doneTicket_ = 0;
        int buttonsDown_ = 0;
        std::vector<ImGuiKey> keysDown_;
    };
}
