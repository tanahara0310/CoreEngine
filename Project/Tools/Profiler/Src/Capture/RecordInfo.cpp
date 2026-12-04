#include "Capture/RecordInfo.h"

#include "Capture/EventTrack.h"
#include "Capture/FrameSnapshot.h"
#include "TracyWorker.hpp"

#include <algorithm>
#include <ctime>
#include <format>
#include <string_view>

namespace CoreEngine::Profiler
{
    namespace
    {
        constexpr std::string_view kEnginePrefix = "CoreEngine v";
        constexpr std::string_view kProjectPrefix = "プロジェクト: ";
        constexpr std::string_view kGpuPrefix = "GPU: ";
        constexpr std::string_view kScreenPrefix = "画面: ";
        constexpr std::string_view kSceneGroup = "シーン";
        constexpr std::string_view kOpenParen = "（";
        constexpr std::string_view kCloseParen = "）";

        /// @brief 「文（名前）」の名前。括弧が無ければ空
        std::string_view NameInParens(std::string_view text)
        {
            const size_t open = text.find(kOpenParen);
            if (open == std::string_view::npos || !text.ends_with(kCloseParen)) {
                return {};
            }
            const size_t begin = open + kOpenParen.size();
            return text.substr(begin, text.size() - kCloseParen.size() - begin);
        }

        void ReadEngineLine(RecordInfo& info, std::string_view line)
        {
            info.engine = line;
            std::string_view rest = line.substr(kEnginePrefix.size());
            const size_t open = rest.find(kOpenParen);
            info.version = rest.substr(0, open);
            const std::string_view paren = open == std::string_view::npos ? std::string_view() : rest.substr(open);
            if (paren.find("Debug") != std::string_view::npos) {
                info.configuration = "Debug";
                info.debugBuild = true;
            } else if (paren.find("Development") != std::string_view::npos) {
                info.configuration = "Development";
            }
        }

        void AddDifference(std::vector<std::string>& out, const char* label, const std::string& before, const std::string& after)
        {
            if (!before.empty() && !after.empty() && before != after) {
                out.push_back(std::format("{}が違います（前 {}・後 {}）", label, before, after));
            }
        }
    }

    RecordInfo ReadRecordInfo(const tracy::Worker& worker, const EventTrack& events, const FrameSnapshot& frames)
    {
        RecordInfo info;
        info.program = worker.GetCaptureProgram();
        info.captureTime = worker.GetCaptureTime();
        info.frameCount = frames.Count();
        info.span = worker.GetLastTime() - worker.GetFirstTime();
        for (const tracy::StringRef& ref : worker.GetAppInfo()) {
            const std::string_view line = worker.GetString(ref);
            if (line.starts_with(kEnginePrefix)) {
                ReadEngineLine(info, line);
            } else if (line.starts_with(kProjectPrefix)) {
                info.project = line.substr(kProjectPrefix.size());
            } else if (line.starts_with(kGpuPrefix)) {
                info.gpu = line.substr(kGpuPrefix.size());
            } else if (line.starts_with(kScreenPrefix)) {
                info.screen = line.substr(kScreenPrefix.size());
            } else if (!line.empty()) {
                info.others.emplace_back(line);
            }
        }

        std::vector<std::string> scenes;
        for (const ProfileEvent& event : events.Events()) {
            if (event.group != kSceneGroup) {
                continue;
            }
            if (!event.text.starts_with("読み終えた") && !event.text.starts_with("1 フレームの中で読み切った")) {
                continue;
            }
            const std::string_view name = NameInParens(event.text);
            if (!name.empty() && (scenes.empty() || scenes.back() != name)) {
                scenes.emplace_back(name);
            }
        }
        for (const std::string& scene : scenes) {
            info.scene += (info.scene.empty() ? "" : " → ") + scene;
        }
        return info;
    }

    std::string CaptureTimeText(uint64_t captureTime)
    {
        if (captureTime == 0) {
            return {};
        }
        const std::time_t time = static_cast<std::time_t>(captureTime);
        std::tm local = {};
        if (localtime_s(&local, &time) != 0) {
            return {};
        }
        return std::format("{:04}-{:02}-{:02} {:02}:{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
    }

    std::vector<std::string> RecordInfoLines(const RecordInfo& info)
    {
        std::vector<std::string> lines;
        if (!info.version.empty()) {
            lines.push_back(std::format("CoreEngine v{}（{}）", info.version,
                info.debugBuild ? "Debug 版の記録。数字は Development より大きく出る" : info.configuration));
        } else if (!info.engine.empty()) {
            lines.push_back(info.engine);
        }
        if (!info.project.empty()) {
            lines.push_back("プロジェクト: " + info.project);
        }
        if (!info.scene.empty()) {
            lines.push_back("シーン: " + info.scene);
        }
        if (!info.screen.empty()) {
            lines.push_back("画面: " + info.screen);
        }
        if (!info.gpu.empty()) {
            lines.push_back("GPU: " + info.gpu);
        }
        for (const std::string& line : info.others) {
            lines.push_back(line);
        }
        return lines;
    }

    std::vector<std::string> ConditionDifferences(const RecordInfo& before, const RecordInfo& after)
    {
        std::vector<std::string> out;
        AddDifference(out, "構成", before.configuration, after.configuration);
        AddDifference(out, "画面の大きさ", before.screen, after.screen);
        AddDifference(out, "シーン", before.scene, after.scene);
        AddDifference(out, "GPU", before.gpu, after.gpu);
        AddDifference(out, "プロジェクト", before.project, after.project);
        return out;
    }
}
