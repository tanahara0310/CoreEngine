#include "pch.h"
#include "Utility/Profiler/ProfileEvents.h"

#ifdef CORE_EDITOR

#include "Utility/Profiler/ProfileZone.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>

namespace CoreEngine::ProfileEvents
{
    namespace
    {
        /// 控えておく長さ
        constexpr auto kKeepDuration = std::chrono::seconds(10);

        /// 控えておく数の上限
        constexpr size_t kMaxEntries = 256;

        /// 数えないフレームにした後、数えないフレームの数
        constexpr int kUnsteadyFrameCount = 2;

        std::mutex& Mutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        std::deque<Entry>& Entries()
        {
            static std::deque<Entry> entries;
            return entries;
        }

        std::atomic<int>& UnsteadyFrames()
        {
            static std::atomic<int> frames{ 0 };
            return frames;
        }

        /// @brief 控えへ 1 件足し、古い物と多すぎる分を捨てる
        void Push(Entry entry)
        {
            std::scoped_lock lock(Mutex());
            std::deque<Entry>& entries = Entries();
            const auto oldest = entry.time - kKeepDuration;
            entries.push_back(std::move(entry));
            while (!entries.empty() && (entries.size() > kMaxEntries || entries.front().time < oldest)) {
                entries.pop_front();
            }
        }
    }

    void Record(std::string_view group, std::string_view text)
    {
        Entry entry;
        entry.time = std::chrono::system_clock::now();
        entry.kind = Kind::Event;
        entry.text.reserve(group.size() + 2 + text.size());
        entry.text.append(group.data(), group.size());
        entry.text += ": ";
        entry.text.append(text.data(), text.size());
        Push(std::move(entry));

#if CORE_TRACY_ENABLED
        if (TracyIsConnected) {
            ProfileDetail::SendEvent(group, text);
        }
#endif
    }

    void RecordLog(Kind kind, std::chrono::system_clock::time_point time, std::string_view text)
    {
        Entry entry;
        entry.time = time;
        entry.kind = kind;
        entry.text.assign(text.data(), text.size());
        Push(std::move(entry));
    }

    std::vector<Entry> Between(std::chrono::system_clock::time_point from, std::chrono::system_clock::time_point to)
    {
        std::vector<Entry> result;
        {
            std::scoped_lock lock(Mutex());
            for (const Entry& entry : Entries()) {
                if (entry.time >= from && entry.time <= to) {
                    result.push_back(entry);
                }
            }
        }
        std::stable_sort(result.begin(), result.end(),
            [](const Entry& a, const Entry& b) { return a.time < b.time; });
        return result;
    }

    void MarkUnsteadyFrame()
    {
        UnsteadyFrames().store(kUnsteadyFrameCount);
    }

    bool ConsumeUnsteadyFrame()
    {
        std::atomic<int>& frames = UnsteadyFrames();
        int current = frames.load();
        while (current > 0) {
            if (frames.compare_exchange_weak(current, current - 1)) {
                return true;
            }
        }
        return false;
    }
}

#endif // CORE_EDITOR
