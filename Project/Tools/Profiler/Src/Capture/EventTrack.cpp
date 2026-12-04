#include "Capture/EventTrack.h"

#include "Capture/SourceInfoCache.h"
#include "Capture/TracyAccess.h"
#include "Capture/ZoneKind.h"

#include <algorithm>
#include <string_view>

namespace CoreEngine::Profiler
{
    namespace
    {
        /// @brief 出来事のメッセージの色（エンジンの kEventColor 0x58A6FF を、受け取り役が持つ並び 0xAABBGGRR にしたもの）
        constexpr uint32_t kEventMessageColor = 0xFF000000u | (0xFFu << 16) | (0xA6u << 8) | 0x58u;

        /// @brief 出来事の無い記録で、1 回の Update で読み込みの区間を探すフレームの数の上限
        constexpr size_t kFramesPerUpdate = 2000;

        constexpr std::string_view kGroupSeparator = ": ";
        constexpr std::string_view kSceneGroup = "シーン";
        constexpr std::string_view kSceneBegin = "読み始めた";
        constexpr std::string_view kSceneEnd = "読み終えた";
        constexpr std::string_view kSceneInstant = "1 フレームの中で読み切った";

        /// @brief 並びの区間とその下に、読み込みの種類の区間があるか。場所の届いていない区間があれば arrived を false にする
        bool HasLoadZone(const tracy::Worker& worker, SourceInfoCache& sources,
            const tracy::Vector<tracy::short_ptr<tracy::ZoneEvent>>& events, size_t firstIndex, int64_t end, int depth, bool& arrived)
        {
            for (size_t i = firstIndex; i < events.size(); ++i) {
                const tracy::ZoneEvent& zone = Access::At(events, i);
                if (zone.Start() >= end) {
                    break;
                }
                const SourceInfo& info = sources.Get(worker, zone.SrcLoc());
                if (!info.resolved) {
                    arrived = false;
                    return false;
                }
                if (info.kind == ZoneKind::Load) {
                    return true;
                }
                if (zone.HasChildren() && depth < Access::kMaxSearchDepth
                    && HasLoadZone(worker, sources, worker.GetZoneChildren(zone.Child()), 0, end, depth + 1, arrived)) {
                    return true;
                }
                if (!arrived) {
                    return false;
                }
            }
            return false;
        }
    }

    void EventTrack::Reset()
    {
        *this = EventTrack{};
    }

    bool EventTrack::IsEventMessage(const tracy::MessageData& message)
    {
        return message.color == kEventMessageColor && message.severity == tracy::MessageSeverity::Info;
    }

    void EventTrack::Update(const tracy::Worker& worker, const FrameSnapshot& frames, SourceInfoCache& sources)
    {
        CopyEvents(worker);
        const size_t complete = CompleteFrameCount(frames);
        const bool framesChanged = complete != lastFrameCount_;
        if (framesChanged || eventsChanged_) {
            for (ProfileEvent& event : events_) {
                event.frame = FrameContaining(frames, event.time);
            }
        }

        bool zonesChanged = false;
        if (!hasEvents_ && checkedZones_ < complete) {
            const size_t before = checkedZones_;
            CheckLoadZones(worker, frames, sources, complete);
            zonesChanged = checkedZones_ != before;
        }
        if (framesChanged || eventsChanged_ || zonesChanged) {
            RebuildLoading(frames, complete);
        }
        lastFrameCount_ = complete;
        eventsChanged_ = false;
    }

    void EventTrack::CopyEvents(const tracy::Worker& worker)
    {
        const auto& messages = worker.GetMessages();
        const size_t count = messages.size();
        if (count == seenMessages_) {
            return;
        }
        size_t first = seenMessages_;
        if (first > count || (first > 0 && &Access::At(messages, first - 1) != lastSeen_)) {
            // 時刻の順を保つために途中へ差し込まれたメッセージがあるので、全部見直す
            events_.clear();
            first = 0;
        }
        for (size_t i = first; i < count; ++i) {
            const tracy::MessageData& message = Access::At(messages, i);
            if (!IsEventMessage(message)) {
                continue;
            }
            const std::string_view full = worker.GetString(message.ref);
            ProfileEvent event;
            event.time = message.time;
            if (const size_t separator = full.find(kGroupSeparator); separator != std::string_view::npos) {
                event.group = full.substr(0, separator);
                event.text = full.substr(separator + kGroupSeparator.size());
            } else {
                event.text = full;
            }
            events_.push_back(std::move(event));
        }
        seenMessages_ = count;
        lastSeen_ = count > 0 ? &Access::At(messages, count - 1) : nullptr;
        hasEvents_ = !events_.empty();
        eventsChanged_ = true;
    }

    void EventTrack::CheckLoadZones(const tracy::Worker& worker, const FrameSnapshot& frames, SourceInfoCache& sources, size_t complete)
    {
        const tracy::ThreadData* thread = frames.MainThread();
        if (!thread) {
            return;
        }
        loadZone_.resize(complete, 0);
        const size_t stop = std::min(complete, checkedZones_ + kFramesPerUpdate);
        for (size_t i = checkedZones_; i < stop; ++i) {
            const FrameTime& frame = frames.At(i);
            bool arrived = true;
            const size_t firstIndex = Access::FirstEndingAfter(worker, thread->timeline, frame.begin);
            const bool load = HasLoadZone(worker, sources, thread->timeline, firstIndex, frame.end, 0, arrived);
            if (!arrived) {
                break;
            }
            loadZone_[i] = load ? 1 : 0;
            checkedZones_ = i + 1;
        }
    }

    void EventTrack::Mark(std::vector<uint8_t>& loading, size_t from, size_t to)
    {
        if (loading.empty() || from > to) {
            return;
        }
        to = std::min(to, loading.size() - 1);
        for (size_t i = from; i <= to; ++i) {
            loading[i] = 1;
        }
    }

    void EventTrack::RebuildLoading(const FrameSnapshot& frames, size_t complete)
    {
        std::vector<uint8_t> loading(complete, 0);
        if (hasEvents_) {
            bool open = false;
            size_t openFrame = 0;
            for (const ProfileEvent& event : events_) {
                if (event.group != kSceneGroup) {
                    continue;
                }
                size_t frame = event.frame;
                if (frame == kNoFrame) {
                    frame = (frames.Count() == 0 || event.time < frames.At(0).begin) ? 0 : frames.Count();
                }
                if (event.text.starts_with(kSceneBegin)) {
                    if (!open) {
                        open = true;
                        openFrame = frame;
                    }
                } else if (event.text.starts_with(kSceneEnd)) {
                    // 読み始めが記録の前なら、記録の最初から読み込み中とみなす
                    Mark(loading, open ? openFrame : 0, frame);
                    open = false;
                } else if (event.text.starts_with(kSceneInstant)) {
                    Mark(loading, frame, frame);
                }
            }
            if (open && complete > 0) {
                Mark(loading, openFrame, complete - 1);
            }
        } else {
            for (size_t i = 0; i < complete && i < loadZone_.size(); ++i) {
                loading[i] = loadZone_[i];
            }
        }

        size_t after = 0;
        size_t index = 0;
        while (index < complete && loading[index] == 0) {
            ++index;
        }
        if (index < complete) {
            while (index < complete && loading[index] != 0) {
                ++index;
            }
            after = index;
        }
        firstAfterLoading_ = complete > 0 ? std::min(after, complete - 1) : 0;

        const size_t common = std::min(loading.size(), loading_.size());
        if (!std::equal(loading.begin(), loading.begin() + static_cast<std::ptrdiff_t>(common), loading_.begin())) {
            ++version_;
        }
        loading_ = std::move(loading);
    }

    std::pair<size_t, size_t> EventTrack::Between(int64_t begin, int64_t end) const
    {
        const auto byTime = [](const ProfileEvent& event, int64_t time) { return event.time < time; };
        const auto first = std::lower_bound(events_.begin(), events_.end(), begin, byTime);
        const auto last = std::lower_bound(first, events_.end(), end, byTime);
        return { static_cast<size_t>(first - events_.begin()), static_cast<size_t>(last - events_.begin()) };
    }
}
