#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>

namespace asst::workshop
{
// Location 是当前画面中识别出的设施位置。空位置表示本页没有加工站，缺帧或被提示遮挡时传 nullopt。
template <typename Location>
class WorkshopEntrance
{
    using Clock = std::chrono::steady_clock;

public:
    enum class Action
    {
        Wait,
        Enter,
        SwipeRight,
        SwipeLeft,
        NudgeRight,
        NotFound
    };

    explicit WorkshopEntrance(bool retry) :
        m_retry(retry)
    {
    }

    Action observe(
        const std::optional<Location>& location,
        bool mini = false,
        Clock::time_point captured_at = Clock::now())
    {
        // 缩放、翻页、遮挡都会使上一次定位失效。
        if (!location || location != m_previous || mini != m_mini_since.has_value()) {
            m_previous = location;
            m_mini_frames = mini ? 1 : 0;
            m_mini_since = mini ? std::optional(captured_at) : std::nullopt;
            return Action::Wait;
        }
        // 慢速截图可能在第三帧就耗完等待时间。小图要同时满足连续帧数和时间下限，避免缩放后误点电梯。
        if (m_mini_since) {
            ++m_mini_frames;
            if (m_mini_frames < 4 || captured_at - *m_mini_since < std::chrono::milliseconds(2500)) {
                return Action::Wait;
            }
        }
        m_mini_since.reset();
        m_previous.reset();
        if (!location->empty()) {
            return Action::Enter;
        }

        // 点击后总览可能还在转场。此时只在当前页重新定位，不再滑动。
        if (m_retry) {
            return Action::Wait;
        }
        static constexpr std::array Moves { Action::SwipeRight, Action::SwipeLeft, Action::NudgeRight };
        return m_swipes < Moves.size() ? Moves[m_swipes++] : Action::NotFound;
    }

private:
    bool m_retry;
    std::size_t m_mini_frames = 0;
    std::size_t m_swipes = 0;
    std::optional<Location> m_previous;
    std::optional<Clock::time_point> m_mini_since;
};
}
