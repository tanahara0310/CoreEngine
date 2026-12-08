#include "pch.h"
#include "RemoteInput.h"
#include "RemoteCommandSupport.h"

#include "EngineSystem/EngineSystem.h"
#include "Input/InputAction.h"
#include "Input/InputBinding.h"
#include "Input/InputQuery.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string_view>

namespace CoreEngine::Editor
{
    void RemoteInput::Initialize(InputQuery* query)
    {
        query_ = query;
    }

    uint64_t RemoteInput::Press(const Target& target, float value, uint32_t frames)
    {
        Apply(target, value);
        const uint64_t releaseFrame = frames > 0 ? frame_ + frames : 0;
        const auto it = std::find_if(held_.begin(), held_.end(), [&](const Held& held) { return held.target == target; });
        if (it != held_.end()) {
            it->releaseFrame = releaseFrame;
        } else {
            held_.push_back({ target, releaseFrame });
        }
        return frames > 0 ? releaseFrame + 2 : 0;
    }

    void RemoteInput::Release(const Target& target)
    {
        Apply(target, 0.0f);
        std::erase_if(held_, [&](const Held& held) { return held.target == target; });
    }

    size_t RemoteInput::ReleaseAll()
    {
        const size_t count = held_.size();
        held_.clear();
        if (query_) {
            query_->ClearInjected();
        }
        return count;
    }

    void RemoteInput::Advance()
    {
        ++frame_;
        std::erase_if(held_, [&](const Held& held) {
            if (held.releaseFrame == 0 || frame_ < held.releaseFrame) {
                return false;
            }
            Apply(held.target, 0.0f);
            return true;
        });
    }

    void RemoteInput::Apply(const Target& target, float value)
    {
        if (!query_) {
            return;
        }
        if (target.kind == Target::Kind::Key) {
            query_->SetInjectedKey(static_cast<uint8_t>(target.code), value > 0.0f);
        } else {
            query_->SetInjectedAction(static_cast<InputAction>(target.code), value);
        }
    }

    namespace
    {
        using json = nlohmann::json;

        constexpr uint32_t kMaxFrames = 100'000;

        enum class Mode
        {
            Tap,
            Hold,
            Release,
        };

        const char* ModeName(Mode mode)
        {
            switch (mode) {
            case Mode::Hold:    return "hold";
            case Mode::Release: return "release";
            default:            return "tap";
            }
        }

        struct PressRequest
        {
            Mode mode = Mode::Tap;
            uint32_t frames = 1;
            float value = 1.0f;
        };

        /// @brief mode・frames・value を読む（value はアクションのときだけ）
        std::optional<PressRequest> ReadPressRequest(RemoteArguments& args, bool allowValue, std::string& error)
        {
            const std::string modeName = args.String("mode", "tap");
            const bool hasFrames = args.Find("frames") != nullptr;
            const double frames = args.Number("frames", 1.0);
            const double value = args.Number("value", 1.0);
            if (args.HasError()) {
                error = args.Error();
                return std::nullopt;
            }

            PressRequest request;
            if (modeName == "tap") {
                request.mode = Mode::Tap;
            } else if (modeName == "hold") {
                request.mode = Mode::Hold;
            } else if (modeName == "release") {
                request.mode = Mode::Release;
            } else {
                error = std::format("mode は tap / hold / release のどれかです（{}）", modeName);
                return std::nullopt;
            }

            if (hasFrames && (std::floor(frames) != frames || frames < 1.0 || frames > static_cast<double>(kMaxFrames))) {
                error = std::format("frames は 1 〜 {} の整数で渡してください", kMaxFrames);
                return std::nullopt;
            }
            if (request.mode == Mode::Hold && !hasFrames) {
                request.frames = 0;
            } else {
                request.frames = static_cast<uint32_t>(frames);
            }

            if (args.Find("value")) {
                if (!allowValue) {
                    error = "value はアクションのときだけ使えます";
                    return std::nullopt;
                }
                if (!(value > 0.0) || value > 1.0) {
                    error = "value は 0 より大きく 1 以下で渡してください";
                    return std::nullopt;
                }
            }
            request.value = static_cast<float>(value);
            return request;
        }

        RemoteOutcome PressInput(RemoteCommandContext& context, const RemoteInput::Target& target,
                                 const PressRequest& request, json body)
        {
            RemoteInput* const input = context.input;
            if (!input) {
                return RemoteReply::Fail("入力を差し込む準備ができていません");
            }
            body["mode"] = ModeName(request.mode);
            body["state"] = PlaybackStateName();

            if (request.mode == Mode::Release) {
                input->Release(target);
                return RemoteReply::Ok(std::move(body));
            }

            body["frames"] = request.frames;
            const uint64_t done = input->Press(target, request.value, request.frames);
            if (request.mode == Mode::Hold) {
                return RemoteReply::Ok(std::move(body));
            }
            return RemoteOutcome::Wait(
                [input, done, body]() -> std::optional<RemoteReply> {
                    if (input->Frame() < done) {
                        return std::nullopt;
                    }
                    return RemoteReply::Ok(body);
                },
                0.0,
                {});
        }

        std::string ActionIdList()
        {
            std::string list;
            for (const InputActionDef& def : InputActions::All()) {
                if (!list.empty()) {
                    list += "・";
                }
                list += def.id;
            }
            return list;
        }
    }

    RemoteOutcome RunInputAction(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string id = args.RequiredString("id");
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        std::string error;
        const std::optional<PressRequest> request = ReadPressRequest(args, true, error);
        if (!request) {
            return RemoteReply::Fail(error);
        }

        const InputAction action = InputActionFromString(id);
        if (action == InputAction::Invalid) {
            return RemoteReply::Fail(std::format("そのアクションはありません: {}（あるのは {}）", id, ActionIdList()));
        }
        const RemoteInput::Target target{ RemoteInput::Target::Kind::Action, static_cast<uint32_t>(action) };
        json body = { { "id", id } };
        if (request->mode != Mode::Release) {
            body["value"] = ShortestDouble(request->value);
        }
        return PressInput(context, target, *request, std::move(body));
    }

    RemoteOutcome RunInputKey(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        std::string key = args.RequiredString("key");
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        std::string error;
        const std::optional<PressRequest> request = ReadPressRequest(args, false, error);
        if (!request) {
            return RemoteReply::Fail(error);
        }

        constexpr std::string_view kPrefix = "Key:";
        if (key.starts_with(kPrefix)) {
            key.erase(0, kPrefix.size());
        }
        const InputBinding binding = InputBinding::DeserializeBody(std::string(kPrefix) + key);
        if (binding.type != BindingType::Keyboard || binding.code == 0) {
            return RemoteReply::Fail(std::format(
                "そのキーはありません: {}（Space・Enter・Escape・A〜Z・0〜9・F1〜F12・Up・Down・Left・Right・LShift・LCtrl など。番号なら 0x39 の形）",
                key));
        }
        const RemoteInput::Target target{ RemoteInput::Target::Kind::Key, binding.code };
        std::string name = binding.SerializeBody();
        if (name.starts_with(kPrefix)) {
            name.erase(0, kPrefix.size());
        }
        return PressInput(context, target, *request, { { "key", name } });
    }

    RemoteOutcome RunInputClear(RemoteCommandContext& context, const nlohmann::json&)
    {
        if (!context.input) {
            return RemoteReply::Fail("入力を差し込む準備ができていません");
        }
        return RemoteReply::Ok({ { "released", context.input->ReleaseAll() } });
    }
}
