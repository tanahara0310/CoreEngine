#include "pch.h"
#include "RemoteLogRelay.h"
#include "RemoteCommands.h"

#include <algorithm>
#include <format>

namespace CoreEngine::Editor
{
    RemoteLogRelay::~RemoteLogRelay()
    {
        Stop();
    }

    void RemoteLogRelay::Start()
    {
        if (listenerId_ != 0) {
            return;
        }
        listenerId_ = Logger::GetInstance().AddListener([this](const Logger::Record& record) { Push(record); });
    }

    void RemoteLogRelay::Stop()
    {
        if (listenerId_ == 0) {
            return;
        }
        Logger::GetInstance().RemoveListener(listenerId_);
        listenerId_ = 0;
    }

    uint64_t RemoteLogRelay::NextIndex() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return nextIndex_;
    }

    std::optional<RemoteLogRelay::Line> RemoteLogRelay::FindSince(
        uint64_t after, std::string_view contains, std::string_view category) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const Line& line : lines_) {
            if (line.index < after) {
                continue;
            }
            if (!category.empty() && !MatchesCategory(line.category, category)) {
                continue;
            }
            if (!contains.empty() && line.text.find(contains) == std::string::npos) {
                continue;
            }
            return line;
        }
        return std::nullopt;
    }

    void RemoteLogRelay::Subscribe(LogLevel minLevel, std::vector<std::string> categories)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        subscribed_ = true;
        subscribeLevel_ = minLevel;
        subscribeCategories_ = std::move(categories);
        subscribeNext_ = nextIndex_;
        captureLevel_ = std::min(static_cast<int>(minLevel), static_cast<int>(LogLevel::Info));
    }

    void RemoteLogRelay::Unsubscribe()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        subscribed_ = false;
        subscribeCategories_.clear();
        captureLevel_ = static_cast<int>(LogLevel::Info);
    }

    RemoteLogRelay::Taken RemoteLogRelay::TakeSubscribed()
    {
        Taken taken;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!subscribed_) {
            return taken;
        }
        const uint64_t oldest = lines_.empty() ? nextIndex_ : lines_.front().index;
        if (subscribeNext_ < oldest) {
            taken.dropped = oldest - subscribeNext_;
            subscribeNext_ = oldest;
        }
        for (const Line& line : lines_) {
            if (line.index < subscribeNext_) {
                continue;
            }
            if (line.level < subscribeLevel_) {
                continue;
            }
            if (!subscribeCategories_.empty()
                && std::none_of(subscribeCategories_.begin(), subscribeCategories_.end(),
                    [&](const std::string& wanted) { return MatchesCategory(line.category, wanted); })) {
                continue;
            }
            taken.lines.push_back(line);
        }
        subscribeNext_ = nextIndex_;
        return taken;
    }

    bool RemoteLogRelay::MatchesCategory(std::string_view lineCategory, std::string_view wanted)
    {
        if (!lineCategory.starts_with(wanted)) {
            return false;
        }
        return lineCategory.size() == wanted.size() || lineCategory[wanted.size()] == '/';
    }

    nlohmann::json RemoteLogRelay::ToJson(const Line& line)
    {
        const std::chrono::zoned_time local{
            std::chrono::current_zone(), std::chrono::time_point_cast<std::chrono::milliseconds>(line.time) };
        return {
            { "index", line.index },
            { "time", std::format("{:%H:%M:%S}", local) },
            { "level", LogLevelName(line.level) },
            { "category", line.category },
            { "text", line.text },
        };
    }

    void RemoteLogRelay::Push(const Logger::Record& record)
    {
        if (static_cast<int>(record.level) < captureLevel_.load(std::memory_order_relaxed)) {
            return;
        }
        Line line;
        line.time = record.time;
        line.level = record.level;
        line.category.assign(record.category);
        line.text.assign(record.text);

        std::lock_guard<std::mutex> lock(mutex_);
        line.index = nextIndex_++;
        lines_.push_back(std::move(line));
        if (lines_.size() > kCapacity) {
            lines_.pop_front();
        }
    }
}
