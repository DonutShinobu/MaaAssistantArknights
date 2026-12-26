#pragma once

#include <array>
#include <cstddef>
#include <optional>

namespace asst::workshop
{
// Location 是当前画面中识别出的设施位置。空位置表示本页没有加工站，缺帧或被提示遮挡时传 nullopt。
template <typename Location>
class WorkshopEntrance
{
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

    Action observe(const std::optional<Location>& location)
    {
        // 两帧位置相同才操作，缩放、翻页、遮挡都会使上一次定位失效。
        if (!location || location != m_previous) {
            m_previous = location;
            return Action::Wait;
        }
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
    std::size_t m_swipes = 0;
    std::optional<Location> m_previous;
};
}
