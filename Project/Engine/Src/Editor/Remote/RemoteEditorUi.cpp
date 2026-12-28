#include "pch.h"
#include "RemoteEditorUi.h"
#include "RemoteCommandSupport.h"

#include <imgui_internal.h>

#include <cfloat>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <unordered_set>

namespace CoreEngine::Editor
{
    namespace
    {
        using json = nlohmann::json;

        constexpr double kUiTimeoutSec = 10.0;
        constexpr int kMaxDragFrames = 600;
        constexpr int kMaxWheelSteps = 200;
        constexpr size_t kMaxListedItems = 3000;

        std::string VisibleText(const char* text)
        {
            if (!text) {
                return {};
            }
            return std::string(text, ImGui::FindRenderedTextEnd(text));
        }
    }

    RemoteEditorUi::~RemoteEditorUi()
    {
        Detach();
    }

    bool RemoteEditorUi::Attach()
    {
        ImGuiContext* const current = ImGui::GetCurrentContext();
        if (!current) {
            return false;
        }
        if (context_ == current) {
            return true;
        }
        Detach();
        context_ = current;
        context_->TestEngine = this;

        const auto add = [this](ImGuiContextHookType type, ImGuiContextHookCallback callback) {
            ImGuiContextHook hook;
            hook.Type = type;
            hook.Callback = callback;
            hook.UserData = this;
            hooks_.push_back(ImGui::AddContextHook(context_, &hook));
        };
        add(ImGuiContextHookType_NewFramePre, &RemoteEditorUi::OnNewFramePre);
        add(ImGuiContextHookType_EndFramePost, &RemoteEditorUi::OnEndFramePost);
        add(ImGuiContextHookType_Shutdown, &RemoteEditorUi::OnShutdown);
        return true;
    }

    void RemoteEditorUi::Detach()
    {
        CancelAll();
        if (context_) {
            for (const ImGuiID hook : hooks_) {
                ImGui::RemoveContextHook(context_, hook);
            }
            context_->TestEngineHookItems = false;
            if (context_->TestEngine == this) {
                context_->TestEngine = nullptr;
            }
        }
        hooks_.clear();
        context_ = nullptr;
        collectingItems_ = 0;
        collecting_.clear();
        collectingIndex_.clear();
        earlyInfo_.clear();
        collectedItems_ = requestedItems_;
    }

    uint64_t RemoteEditorUi::RequestItems()
    {
        return ++requestedItems_;
    }

    const std::vector<RemoteEditorUi::Item>* RemoteEditorUi::FindItems(uint64_t ticket) const
    {
        return collectedItems_ >= ticket ? &items_ : nullptr;
    }

    uint64_t RemoteEditorUi::Queue(std::vector<Step> steps)
    {
        const uint64_t ticket = ++queuedTicket_;
        if (steps.empty()) {
            doneTicket_ = ticket;
            return ticket;
        }
        for (size_t i = 0; i < steps.size(); ++i) {
            steps_.push_back({ std::move(steps[i]), ticket, i + 1 == steps.size() });
        }
        return ticket;
    }

    bool RemoteEditorUi::IsDone(uint64_t ticket) const
    {
        return doneTicket_ >= ticket;
    }

    void RemoteEditorUi::CancelAll()
    {
        steps_.clear();
        if (context_) {
            ImGuiIO& io = context_->IO;
            for (int button = 0; button < ImGuiMouseButton_COUNT; ++button) {
                if ((buttonsDown_ & (1 << button)) != 0) {
                    io.AddMouseButtonEvent(button, false);
                }
            }
            for (const ImGuiKey key : keysDown_) {
                io.AddKeyEvent(key, false);
            }
            if (buttonsDown_ != 0) {
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            }
        }
        buttonsDown_ = 0;
        keysDown_.clear();
        finishingTicket_ = 0;
        doneTicket_ = queuedTicket_;
    }

    ImGuiID RemoteEditorUi::FindViewportAt(const ImVec2& point)
    {
        const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        for (int i = platform.Viewports.Size - 1; i >= 0; --i) {
            const ImGuiViewport* const viewport = platform.Viewports[i];
            if (point.x >= viewport->Pos.x && point.y >= viewport->Pos.y &&
                point.x < viewport->Pos.x + viewport->Size.x && point.y < viewport->Pos.y + viewport->Size.y) {
                return viewport->ID;
            }
        }
        return 0;
    }

    ImGuiKey RemoteEditorUi::FindKey(const std::string& name)
    {
        static constexpr std::pair<const char*, const char*> kAliases[] = {
            { "Esc", "Escape" }, { "Return", "Enter" }, { "Del", "Delete" },
            { "Left", "LeftArrow" }, { "Right", "RightArrow" }, { "Up", "UpArrow" }, { "Down", "DownArrow" },
        };
        std::string wanted = name;
        for (const auto& [alias, actual] : kAliases) {
            if (_stricmp(wanted.c_str(), alias) == 0) {
                wanted = actual;
                break;
            }
        }
        for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
            const char* const keyName = ImGui::GetKeyName(static_cast<ImGuiKey>(key));
            if (keyName && _stricmp(keyName, wanted.c_str()) == 0) {
                return static_cast<ImGuiKey>(key);
            }
        }
        return ImGuiKey_None;
    }

    void RemoteEditorUi::OnItemAdd(ImGuiContext& context, ImGuiID id, const ImRect& rect, const ImGuiLastItemData* data)
    {
        if (collectingItems_ == 0 || id == 0) {
            return;
        }
        const ImRect bounds = data ? data->Rect : rect;
        Item item;
        item.id = id;
        item.min = bounds.Min;
        item.max = bounds.Max;
        if (const ImGuiWindow* const window = context.CurrentWindow) {
            const ImGuiWindow* const root = window->RootWindow ? window->RootWindow : window;
            item.windowName = root->Name ? root->Name : "";
            item.window = VisibleText(root->Name);
            if (item.window.empty()) {
                item.window = item.windowName;
            }
            item.viewport = window->ViewportId;
            item.isWindow = id == window->ID;
            item.visible = !window->Hidden && (item.isWindow || bounds.Overlaps(window->ClipRect));
        }
        // 名前を部品より先に渡す部品（タブなど）は、控えておいた名前を付ける
        if (const auto early = earlyInfo_.find(id); early != earlyInfo_.end()) {
            item.name = early->second.first;
            item.label = VisibleText(item.name.c_str());
            item.status = early->second.second;
        }
        collectingIndex_[id] = collecting_.size();
        collecting_.push_back(std::move(item));
    }

    void RemoteEditorUi::OnItemInfo(ImGuiID id, const char* label, int flags)
    {
        if (collectingItems_ == 0) {
            return;
        }
        const auto found = collectingIndex_.find(id);
        if (found == collectingIndex_.end()) {
            earlyInfo_[id] = { label ? label : "", flags };
            return;
        }
        Item& item = collecting_[found->second];
        item.name = label ? label : "";
        item.label = VisibleText(label);
        item.status = flags;
    }

    const char* RemoteEditorUi::FindLabel(ImGuiID id) const
    {
        for (const Item& item : items_) {
            if (item.id == id && !item.name.empty()) {
                return item.name.c_str();
            }
        }
        return nullptr;
    }

    void RemoteEditorUi::OnNewFramePre(ImGuiContext* context, ImGuiContextHook* hook)
    {
        static_cast<RemoteEditorUi*>(hook->UserData)->BeginFrame(*context);
    }

    void RemoteEditorUi::OnEndFramePost(ImGuiContext* context, ImGuiContextHook* hook)
    {
        static_cast<RemoteEditorUi*>(hook->UserData)->EndFrame(*context);
    }

    void RemoteEditorUi::OnShutdown(ImGuiContext* context, ImGuiContextHook* hook)
    {
        auto* const self = static_cast<RemoteEditorUi*>(hook->UserData);
        if (self->context_ == context) {
            context->TestEngineHookItems = false;
            context->TestEngine = nullptr;
            self->context_ = nullptr;
            self->hooks_.clear();
            self->steps_.clear();
            self->buttonsDown_ = 0;
            self->keysDown_.clear();
            self->doneTicket_ = self->queuedTicket_;
            self->collectingItems_ = 0;
            self->collectedItems_ = self->requestedItems_;
        }
    }

    void RemoteEditorUi::BeginFrame(ImGuiContext& context)
    {
        if (collectingItems_ == 0 && requestedItems_ > collectedItems_) {
            collectingItems_ = requestedItems_;
            collecting_.clear();
            collectingIndex_.clear();
            earlyInfo_.clear();
            context.TestEngineHookItems = true;
        }
        if (!steps_.empty()) {
            QueuedStep queued = std::move(steps_.front());
            steps_.pop_front();
            Apply(context.IO, queued.step);
            if (queued.last) {
                finishingTicket_ = queued.ticket;
            }
        }
    }

    void RemoteEditorUi::EndFrame(ImGuiContext& context)
    {
        if (collectingItems_ != 0) {
            items_ = std::move(collecting_);
            collecting_.clear();
            collectingIndex_.clear();
            earlyInfo_.clear();
            collectedItems_ = collectingItems_;
            collectingItems_ = 0;
            context.TestEngineHookItems = false;
        }
        if (finishingTicket_ != 0) {
            doneTicket_ = finishingTicket_;
            finishingTicket_ = 0;
        }
    }

    void RemoteEditorUi::Apply(ImGuiIO& io, const Step& step)
    {
        if (step.leave) {
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseViewportEvent(0);
        } else if (step.mouse) {
            io.AddMouseViewportEvent(step.viewport);
            io.AddMousePosEvent(step.mouse->x, step.mouse->y);
        }
        if (step.button >= 0 && step.button < ImGuiMouseButton_COUNT) {
            io.AddMouseButtonEvent(step.button, step.down);
            if (step.down) {
                buttonsDown_ |= 1 << step.button;
            } else {
                buttonsDown_ &= ~(1 << step.button);
            }
        }
        if (step.wheel != 0.0f) {
            io.AddMouseWheelEvent(0.0f, step.wheel);
        }
        for (const auto& [key, down] : step.keys) {
            io.AddKeyEvent(key, down);
            if (down) {
                keysDown_.push_back(key);
            } else {
                std::erase(keysDown_, key);
            }
        }
        if (!step.text.empty()) {
            io.AddInputCharactersUTF8(step.text.c_str());
        }
    }

    // ── 命令 ──────────────────────────────────────────

    namespace
    {
        using Item = RemoteEditorUi::Item;
        using Step = RemoteEditorUi::Step;

        json ItemToJson(const Item& item)
        {
            const float width = item.max.x - item.min.x;
            const float height = item.max.y - item.min.y;
            json body = {
                { "label", item.label },
                { "window", item.window },
                { "rect", json::array({ ShortestDouble(item.min.x), ShortestDouble(item.min.y),
                                        ShortestDouble(width), ShortestDouble(height) }) },
                { "center", json::array({ ShortestDouble(item.min.x + width * 0.5f), ShortestDouble(item.min.y + height * 0.5f) }) },
                { "visible", item.visible },
            };
            if (item.name != item.label) {
                body["name"] = item.name;
            }
            if (item.isWindow) {
                body["isWindow"] = true;
            }
            if ((item.status & ImGuiItemStatusFlags_Checkable) != 0) {
                body["checked"] = (item.status & ImGuiItemStatusFlags_Checked) != 0;
            }
            if ((item.status & ImGuiItemStatusFlags_Openable) != 0) {
                body["opened"] = (item.status & ImGuiItemStatusFlags_Opened) != 0;
            }
            if ((item.status & ImGuiItemStatusFlags_Inputable) != 0) {
                body["input"] = true;
            }
            return body;
        }

        bool InWindow(const Item& item, const std::string& window)
        {
            return window.empty() || item.window == window || item.windowName == window;
        }

        ImVec2 Center(const Item& item)
        {
            return ImVec2((item.min.x + item.max.x) * 0.5f, (item.min.y + item.max.y) * 0.5f);
        }

        /// @brief 名前と窓で部品を 1 つ選ぶ（見える名前が合うものを先に、無ければ名前のまま合うもの）
        const Item* PickItem(const std::vector<Item>& items, const std::string& label, const std::string& window,
                             std::string& error)
        {
            std::vector<const Item*> byLabel;
            std::vector<const Item*> byName;
            for (const Item& item : items) {
                if (item.isWindow || !InWindow(item, window)) {
                    continue;
                }
                if (item.label == label) {
                    byLabel.push_back(&item);
                } else if (item.name == label) {
                    byName.push_back(&item);
                }
            }
            // 同じ番号の部品が重なっているときは、見えているほうを残す
            std::vector<const Item*> found;
            std::unordered_set<ImGuiID> seen;
            const std::vector<const Item*>& candidates = byLabel.empty() ? byName : byLabel;
            for (const bool wantVisible : { true, false }) {
                for (const Item* const item : candidates) {
                    if (item->visible == wantVisible && seen.insert(item->id).second) {
                        found.push_back(item);
                    }
                }
            }
            const std::string where = window.empty() ? std::string("画面") : std::format("窓「{}」", window);
            if (found.empty()) {
                error = std::format("「{}」という部品が{}にありません（ui.items で一覧）", label, where);
                return nullptr;
            }
            std::vector<const Item*> visible;
            for (const Item* const item : found) {
                if (item->visible) {
                    visible.push_back(item);
                }
            }
            if (visible.size() == 1) {
                return visible.front();
            }
            if (visible.empty()) {
                error = std::format("「{}」は描いていますが見えていません（スクロールの外にあるなど）", label);
                return nullptr;
            }
            std::string list;
            for (const Item* const item : visible) {
                const ImVec2 center = Center(*item);
                list += list.empty() ? "" : " / ";
                list += std::format("{} ({:.0f}, {:.0f})", item->window, center.x, center.y);
            }
            error = std::format("「{}」が{}に {} 個あります。window で絞るか x・y で押してください: {}",
                label, where, visible.size(), list);
            return nullptr;
        }

        Step MouseAt(const ImVec2& point, ImGuiID viewport)
        {
            Step step;
            step.mouse = point;
            step.viewport = viewport;
            return step;
        }

        Step Leave()
        {
            Step step;
            step.leave = true;
            return step;
        }

        Step Button(const ImVec2& point, ImGuiID viewport, int button, bool down)
        {
            Step step = MouseAt(point, viewport);
            step.button = button;
            step.down = down;
            return step;
        }

        std::vector<Step> ClickSteps(const ImVec2& point, ImGuiID viewport, int button, bool twice)
        {
            std::vector<Step> steps;
            steps.push_back(MouseAt(point, viewport));
            for (int i = 0; i < (twice ? 2 : 1); ++i) {
                steps.push_back(Button(point, viewport, button, true));
                steps.push_back(Button(point, viewport, button, false));
            }
            steps.push_back(Leave());
            return steps;
        }

        /// @brief 組み合わせるキーを読む
        std::vector<ImGuiKey> ReadModifiers(RemoteArguments& args)
        {
            std::vector<ImGuiKey> modifiers;
            if (args.Bool("ctrl", false)) modifiers.push_back(ImGuiMod_Ctrl);
            if (args.Bool("shift", false)) modifiers.push_back(ImGuiMod_Shift);
            if (args.Bool("alt", false)) modifiers.push_back(ImGuiMod_Alt);
            return modifiers;
        }

        /// @brief キーをまとめて押すか離す
        Step Keys(const std::vector<ImGuiKey>& keys, bool down)
        {
            Step step;
            for (const ImGuiKey key : keys) {
                step.keys.emplace_back(key, down);
            }
            return step;
        }

        /// @brief マウスを置き、キーを押しながらホイールを 1 目盛りずつ回す（マウスは置いたまま）
        std::vector<Step> HoverSteps(const ImVec2& point, ImGuiID viewport, int wheel, const std::vector<ImGuiKey>& modifiers)
        {
            std::vector<Step> steps;
            steps.push_back(MouseAt(point, viewport));
            if (wheel == 0) {
                return steps;
            }
            if (!modifiers.empty()) {
                steps.push_back(Keys(modifiers, true));
            }
            for (int i = 0; i < std::abs(wheel); ++i) {
                Step step;
                step.wheel = wheel > 0 ? 1.0f : -1.0f;
                steps.push_back(std::move(step));
            }
            if (!modifiers.empty()) {
                steps.push_back(Keys(modifiers, false));
            }
            return steps;
        }

        std::vector<Step> DragSteps(const ImVec2& from, const ImVec2& delta, int frames, ImGuiID viewport, int button)
        {
            std::vector<Step> steps;
            steps.push_back(MouseAt(from, viewport));
            steps.push_back(Button(from, viewport, button, true));
            ImVec2 point = from;
            ImGuiID pointViewport = viewport;
            for (int i = 1; i <= frames; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(frames);
                point = ImVec2(from.x + delta.x * t, from.y + delta.y * t);
                const ImGuiID under = RemoteEditorUi::FindViewportAt(point);
                pointViewport = under != 0 ? under : viewport;
                steps.push_back(MouseAt(point, pointViewport));
            }
            steps.push_back(Button(point, pointViewport, button, false));
            steps.push_back(Leave());
            return steps;
        }

        /// @brief "left" / "right" / "middle" をボタンの番号にする
        bool ParseButton(const std::string& name, int& button)
        {
            if (name.empty() || name == "left") {
                button = ImGuiMouseButton_Left;
            } else if (name == "right") {
                button = ImGuiMouseButton_Right;
            } else if (name == "middle") {
                button = ImGuiMouseButton_Middle;
            } else {
                return false;
            }
            return true;
        }

        /// @brief 押す場所の指定（名前か座標）
        struct Target
        {
            std::string label;
            std::string window;
            std::optional<ImVec2> point;
        };

        /// @brief label か x・y を読む
        bool ReadTarget(RemoteArguments& args, Target& target, std::string& error)
        {
            target.label = args.String("label");
            target.window = args.String("window");
            const bool hasX = args.Find("x") != nullptr;
            const bool hasY = args.Find("y") != nullptr;
            const double x = args.Number("x", 0.0);
            const double y = args.Number("y", 0.0);
            if (args.HasError()) {
                error = args.Error();
                return false;
            }
            if (hasX != hasY) {
                error = "x と y は組で渡してください";
                return false;
            }
            if (target.label.empty() == !hasX) {
                error = "label か x・y のどちらか一方を渡してください";
                return false;
            }
            if (hasX) {
                target.point = ImVec2(static_cast<float>(x), static_cast<float>(y));
            }
            return true;
        }

        /// @brief 場所を決めてから入力を積み、差し込み終えたら返事をする
        /// @param build 場所とビューポートから 1 フレームずつの入力を作る
        RemoteOutcome QueueAtTarget(RemoteEditorUi* ui, Target target,
                                    std::function<std::vector<Step>(const ImVec2&, ImGuiID)> build)
        {
            struct State
            {
                uint64_t itemsTicket = 0;
                uint64_t inputTicket = 0;
                json body = json::object();
            };
            auto state = std::make_shared<State>();
            if (target.point) {
                const ImVec2 point = *target.point;
                state->body = { { "x", ShortestDouble(point.x) }, { "y", ShortestDouble(point.y) } };
                state->inputTicket = ui->Queue(build(point, RemoteEditorUi::FindViewportAt(point)));
            } else {
                state->itemsTicket = ui->RequestItems();
            }
            return RemoteOutcome::Wait(
                [ui, state, target, build]() -> std::optional<RemoteReply> {
                    if (state->inputTicket == 0) {
                        const std::vector<Item>* const items = ui->FindItems(state->itemsTicket);
                        if (!items) {
                            return std::nullopt;
                        }
                        std::string error;
                        const Item* const item = PickItem(*items, target.label, target.window, error);
                        if (!item) {
                            return RemoteReply::Fail(error);
                        }
                        state->body = ItemToJson(*item);
                        state->inputTicket = ui->Queue(build(Center(*item), item->viewport));
                        return std::nullopt;
                    }
                    if (!ui->IsDone(state->inputTicket)) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok(state->body);
                },
                kUiTimeoutSec,
                "エディタの画面が時間内に進みませんでした",
                [ui]() { ui->CancelAll(); });
        }

        RemoteEditorUi* AttachUi(const RemoteCommandContext& context)
        {
            RemoteEditorUi* const ui = context.ui;
            return ui && ui->Attach() ? ui : nullptr;
        }
    }

    RemoteOutcome RunUiItems(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string window = args.String("window");
        const std::string contains = args.String("contains");
        const bool all = args.Bool("all", false);
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        RemoteEditorUi* const ui = AttachUi(context);
        if (!ui) {
            return RemoteReply::Fail("エディタの画面がまだありません");
        }
        const uint64_t ticket = ui->RequestItems();
        return RemoteOutcome::Wait(
            [ui, ticket, window, contains, all]() -> std::optional<RemoteReply> {
                const std::vector<Item>* const items = ui->FindItems(ticket);
                if (!items) {
                    return std::nullopt;
                }
                json list = json::array();
                size_t matched = 0;
                std::unordered_set<ImGuiID> seen;
                for (const Item& item : *items) {
                    if (!InWindow(item, window) || (!all && item.label.empty())) {
                        continue;
                    }
                    if (!contains.empty() && item.label.find(contains) == std::string::npos &&
                        item.name.find(contains) == std::string::npos) {
                        continue;
                    }
                    if (!seen.insert(item.id).second) {
                        continue;
                    }
                    ++matched;
                    if (list.size() < kMaxListedItems) {
                        list.push_back(ItemToJson(item));
                    }
                }
                json body = { { "items", std::move(list) }, { "count", matched } };
                if (matched > kMaxListedItems) {
                    body["truncated"] = true;
                }
                return RemoteReply::Ok(std::move(body));
            },
            kUiTimeoutSec,
            "エディタの画面が時間内に進みませんでした");
    }

    RemoteOutcome RunUiClick(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        Target target;
        std::string error;
        if (!ReadTarget(args, target, error)) {
            return RemoteReply::Fail(error);
        }
        int button = 0;
        if (!ParseButton(args.String("button"), button)) {
            return RemoteReply::Fail("button は left・right・middle のどれかで渡してください");
        }
        const bool twice = args.Bool("double", false);
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        RemoteEditorUi* const ui = AttachUi(context);
        if (!ui) {
            return RemoteReply::Fail("エディタの画面がまだありません");
        }
        return QueueAtTarget(ui, std::move(target), [button, twice](const ImVec2& point, ImGuiID viewport) {
            return ClickSteps(point, viewport, button, twice);
        });
    }

    RemoteOutcome RunUiHover(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        Target target;
        std::string error;
        if (!ReadTarget(args, target, error)) {
            return RemoteReply::Fail(error);
        }
        const double wheel = args.Number("wheel", 0.0);
        std::vector<ImGuiKey> modifiers = ReadModifiers(args);
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        if (wheel != std::floor(wheel) || std::abs(wheel) > kMaxWheelSteps) {
            return RemoteReply::Fail(std::format("wheel は -{0} 〜 {0} の整数で渡してください", kMaxWheelSteps));
        }
        RemoteEditorUi* const ui = AttachUi(context);
        if (!ui) {
            return RemoteReply::Fail("エディタの画面がまだありません");
        }
        return QueueAtTarget(ui, std::move(target),
            [count = static_cast<int>(wheel), modifiers = std::move(modifiers)](const ImVec2& point, ImGuiID viewport) {
                return HoverSteps(point, viewport, count, modifiers);
            });
    }

    RemoteOutcome RunUiDrag(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        Target target;
        std::string error;
        if (!ReadTarget(args, target, error)) {
            return RemoteReply::Fail(error);
        }
        if (!args.Find("dx") || !args.Find("dy")) {
            return RemoteReply::Fail("dx と dy（動かす量）を渡してください");
        }
        const double dx = args.Number("dx", 0.0);
        const double dy = args.Number("dy", 0.0);
        const double frames = args.Number("frames", 10.0);
        int button = 0;
        if (!ParseButton(args.String("button"), button)) {
            return RemoteReply::Fail("button は left・right・middle のどれかで渡してください");
        }
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        if (frames < 1.0 || frames > kMaxDragFrames || frames != std::floor(frames)) {
            return RemoteReply::Fail(std::format("frames は 1 〜 {} の整数で渡してください", kMaxDragFrames));
        }
        RemoteEditorUi* const ui = AttachUi(context);
        if (!ui) {
            return RemoteReply::Fail("エディタの画面がまだありません");
        }
        const ImVec2 delta(static_cast<float>(dx), static_cast<float>(dy));
        const int count = static_cast<int>(frames);
        return QueueAtTarget(ui, std::move(target), [delta, count, button](const ImVec2& point, ImGuiID viewport) {
            return DragSteps(point, delta, count, viewport, button);
        });
    }

    RemoteOutcome RunUiType(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string text = args.String("text");
        const std::string keyName = args.String("key");
        const bool ctrl = args.Bool("ctrl", false);
        const bool shift = args.Bool("shift", false);
        const bool alt = args.Bool("alt", false);
        const std::vector<ImGuiKey> modifiers = ReadModifiers(args);
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        if (text.empty() == keyName.empty()) {
            return RemoteReply::Fail("text か key のどちらか一方を渡してください");
        }
        RemoteEditorUi* const ui = AttachUi(context);
        if (!ui) {
            return RemoteReply::Fail("エディタの画面がまだありません");
        }

        std::vector<Step> steps;
        json body;
        if (!text.empty()) {
            if (!modifiers.empty()) {
                return RemoteReply::Fail("ctrl・shift・alt は key と組で使ってください");
            }
            Step step;
            step.text = text;
            steps.push_back(std::move(step));
            body = { { "text", text } };
        } else {
            const ImGuiKey key = RemoteEditorUi::FindKey(keyName);
            if (key == ImGuiKey_None) {
                return RemoteReply::Fail(std::format("キー {} はありません（例 Enter・Tab・Escape・Delete・Backspace・A・F5・LeftArrow）", keyName));
            }
            if (!modifiers.empty()) {
                steps.push_back(Keys(modifiers, true));
            }
            steps.push_back(Keys({ key }, true));
            steps.push_back(Keys({ key }, false));
            if (!modifiers.empty()) {
                steps.push_back(Keys(modifiers, false));
            }
            body = { { "key", ImGui::GetKeyName(key) }, { "ctrl", ctrl }, { "shift", shift }, { "alt", alt } };
        }

        const uint64_t ticket = ui->Queue(std::move(steps));
        return RemoteOutcome::Wait(
            [ui, ticket, body]() -> std::optional<RemoteReply> {
                if (!ui->IsDone(ticket)) {
                    return std::nullopt;
                }
                return RemoteReply::Ok(body);
            },
            kUiTimeoutSec,
            "エディタの画面が時間内に進みませんでした",
            [ui]() { ui->CancelAll(); });
    }
}

// ── ImGui の試験の口（IMGUI_ENABLE_TEST_ENGINE） ──────────────

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* item_data)
{
    if (auto* const ui = static_cast<CoreEngine::Editor::RemoteEditorUi*>(ctx->TestEngine)) {
        ui->OnItemAdd(*ctx, id, bb, item_data);
    }
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext* ctx, ImGuiID id, const char* label, ImGuiItemStatusFlags flags)
{
    if (auto* const ui = static_cast<CoreEngine::Editor::RemoteEditorUi*>(ctx->TestEngine)) {
        ui->OnItemInfo(id, label, flags);
    }
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...)
{
}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext* ctx, ImGuiID id)
{
    const auto* const ui = static_cast<const CoreEngine::Editor::RemoteEditorUi*>(ctx->TestEngine);
    return ui ? ui->FindLabel(id) : nullptr;
}
