#pragma once

#include <cstdlib>
#include <optional>

namespace asst::workshop
{
// 配方列表从顶部排序栏下方开始，一直延伸到屏幕底部。
constexpr int RecipeListTop = 78;

// 首次找到图标时列表可能仍在滑动。丢失目标时只能用上次位置判断滚动方向，不能沿用旧坐标点击。
template <typename Location>
class RecipeSelection
{
public:
    enum class Action
    {
        Wait,
        Select,
        SwipeDown,
        SwipeUp
    };

    explicit RecipeSelection(const Location& first) :
        m_last(first)
    {
    }

    Action observe(const std::optional<Location>& item, int bottom)
    {
        if (item) {
            const bool stable = m_misses == 0 && std::abs(item->x - m_last.x) <= 2 && std::abs(item->y - m_last.y) <= 2;
            m_misses = 0;
            m_last = *item;
            return stable ? Action::Select : Action::Wait;
        }

        // 只有边缘的图标连续两帧丢失才回滚一次，之后仍要求重新匹配两帧。
        if (++m_misses != 2 || m_adjusted) {
            return Action::Wait;
        }
        constexpr int Margin = 48;
        if (m_last.y <= RecipeListTop + Margin) {
            m_adjusted = true;
            return Action::SwipeDown;
        }
        if (m_last.y + m_last.height >= bottom - Margin) {
            m_adjusted = true;
            return Action::SwipeUp;
        }
        return Action::Wait;
    }

private:
    Location m_last;
    int m_misses = 0;
    bool m_adjusted = false;
};
}
