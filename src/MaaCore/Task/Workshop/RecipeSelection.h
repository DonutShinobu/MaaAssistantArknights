#pragma once

#include <cstdlib>
#include <optional>

namespace asst::workshop
{
// 配方列表从顶部排序栏下方开始，一直延伸到屏幕底部。
constexpr int RecipeListTop = 78;

// 每次查完当前页才决定下一步。位移按上次的滑动方向计算，不能确认两页重叠时为 nullopt。
class RecipePager
{
public:
    // 返回手指的纵向滑动距离，0 表示结束查找。
    int next_swipe(std::optional<int> advance)
    {
        constexpr int MaxSwipes = 16;
        constexpr int ShortSwipe = 245;
        m_still = advance && *advance <= 3 ? m_still + 1 : 0;
        // 连续两次原地不动才视为到头。从当前位置反向细查一次，覆盖初始位置不在列表顶部的情况。
        if (m_swipes >= MaxSwipes || m_still >= 2) {
            if (m_returning) {
                return 0;
            }
            m_returning = true;
            m_swipes = 0;
            m_still = 0;
        }

        ++m_swipes;
        if (m_returning) {
            return ShortSwipe;
        }
        // 两页之间可能跳过了整张图标。只回拉一次，然后改用小步，避免在同一处来回滑动。
        if (m_swipes > 1 && !advance && !m_short) {
            m_short = true;
            return 180;
        }
        return m_short ? -ShortSwipe : -320;
    }

private:
    int m_swipes = 0;
    int m_still = 0;
    bool m_short = false;
    bool m_returning = false;
};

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
