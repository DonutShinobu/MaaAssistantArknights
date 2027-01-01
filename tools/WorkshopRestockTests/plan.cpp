#include "Task/Workshop/RecipeSelection.h"
#include "Task/Workshop/WorkshopEntrance.h"
#include "Task/Workshop/WorkshopPlan.h"

#include <cassert>
#include <chrono>
#include <iostream>

using namespace asst::workshop;

static void test_workshop_entrance()
{
    // 用位置标签代替图像矩形。只有连续两帧的同一目标可以触发点击。
    using Entrance = WorkshopEntrance<std::string>;
    using Action = Entrance::Action;
    const std::string full = "full";
    const std::string mini = "mini";
    const std::string offscreen;

    Entrance first(false);
    assert(first.observe(full) == Action::Wait);
    for (int i = 0; i < 20; ++i) {
        assert(first.observe(std::nullopt) == Action::Wait);
    }
    assert(first.observe(full) == Action::Wait);
    using namespace std::chrono_literals;
    const auto t = std::chrono::steady_clock::time_point {};
    // 复扫仓库后返回基建，连续两帧小图相隔约一秒，之后才恢复到普通视图。
    assert(first.observe(mini, true, t) == Action::Wait);
    assert(first.observe(mini, true, t + 993ms) == Action::Wait);
    assert(first.observe(full, false, t + 1500ms) == Action::Wait);
    assert(first.observe(full, false, t + 1800ms) == Action::Enter);

    // 慢速截图时，即使第三帧已越过等待时间，下一帧仍可能变成普通视图。
    Entrance slow(false);
    assert(slow.observe(mini, true, t) == Action::Wait);
    assert(slow.observe(mini, true, t + 1243ms) == Action::Wait);
    assert(slow.observe(mini, true, t + 2624ms) == Action::Wait);
    assert(slow.observe(full, false, t + 3400ms) == Action::Wait);
    assert(slow.observe(full, false, t + 3800ms) == Action::Enter);

    // 足够多的快速截图也不能跳过原有的时间下限。
    Entrance fast(false);
    for (int i = 0; i < 5; ++i) {
        assert(fast.observe(mini, true, t + i * 500ms) == Action::Wait);
    }
    assert(fast.observe(mini, true, t + 2500ms) == Action::Enter);

    // 真正的小图仍能使用。遮挡、移动和缩放都要重新计时。
    Entrance compact(false);
    assert(compact.observe(mini, true, t) == Action::Wait);
    assert(compact.observe(mini, true, t + 2499ms) == Action::Wait);
    assert(compact.observe(std::nullopt, false, t + 2500ms) == Action::Wait);
    assert(compact.observe(mini, true, t + 3s) == Action::Wait);
    assert(compact.observe(mini, true, t + 4s) == Action::Wait);
    assert(compact.observe("shifted", true, t + 5s) == Action::Wait);
    assert(compact.observe("shifted", true, t + 6s) == Action::Wait);
    assert(compact.observe("shifted", true, t + 7500ms) == Action::Wait);
    assert(compact.observe("shifted", true, t + 8s) == Action::Enter);

    Entrance search(false);
    for (const auto move : { Action::SwipeRight, Action::SwipeLeft, Action::NudgeRight, Action::NotFound }) {
        assert(search.observe(offscreen) == Action::Wait);
        assert(search.observe(std::nullopt) == Action::Wait);
        assert(search.observe(offscreen) == Action::Wait);
        assert(search.observe(offscreen) == move);
    }

    Entrance retry(true);
    for (int i = 0; i < 8; ++i) {
        assert(retry.observe(offscreen) == Action::Wait);
    }
    assert(retry.observe(mini, true, t) == Action::Wait);
    assert(retry.observe(mini, true, t + 1200ms) == Action::Wait);
    assert(retry.observe(full) == Action::Wait);
    assert(retry.observe(std::nullopt) == Action::Wait);
    assert(retry.observe(full) == Action::Wait);
    assert(retry.observe(full) == Action::Enter);
}

static void test_recipe_paging()
{
    // 第一页、正常翻页都向列表底部查找。突然失去重叠时先回拉，再用小步向前查找。
    RecipePager gap;
    const int forward = gap.next_swipe(std::nullopt);
    assert(forward < 0);
    assert(gap.next_swipe(462) == forward);
    assert(gap.next_swipe(std::nullopt) > 0);
    const int slow = gap.next_swipe(196);
    assert(slow < 0 && slow > forward);
    assert(gap.next_swipe(std::nullopt) == slow);

    // 一次滑动未生效不算到头。到底后换向，反向也到底时停止。
    RecipePager end;
    assert(end.next_swipe(std::nullopt) == forward);
    assert(end.next_swipe(0) == forward);
    assert(end.next_swipe(372) == forward);
    assert(end.next_swipe(2) == forward);
    assert(end.next_swipe(0) == -slow);
    assert(end.next_swipe(std::nullopt) == -slow);
    assert(end.next_swipe(0) == -slow);
    assert(end.next_swipe(0) == 0);

    // 动态画面始终无法确认位置，也不能无限滑动。
    for (const std::optional<int> movement : { std::optional<int> {}, std::optional<int> { 277 } }) {
        RecipePager bounded;
        for (int swipe = 0; swipe < 32; ++swipe) {
            const int dy = bounded.next_swipe(movement);
            assert(dy != 0);
            if (swipe >= 16) {
                assert(dy == -slow);
            }
        }
        assert(bounded.next_swipe(movement) == 0);
    }
}

static void test_recipe_selection()
{
    struct Icon
    {
        int x;
        int y;
        int height;
    };

    using Selection = RecipeSelection<Icon>;
    using Action = Selection::Action;
    // 装置图标从 y=105 滚到 y=79。旧搜索框从 y=85 才开始，复核时截掉了图标顶部。
    const Icon moving { 759, 105, 140 };
    const Icon settled { 759, 79, 140 };
    assert(RecipeListTop <= settled.y);
    Selection top(moving);
    assert(top.observe(settled, 720) == Action::Wait);
    assert(top.observe(settled, 720) == Action::Select);

    Selection lost(moving);
    assert(lost.observe(std::nullopt, 720) == Action::Wait);
    assert(lost.observe(std::nullopt, 720) == Action::SwipeDown);
    assert(lost.observe(settled, 720) == Action::Wait);
    assert(lost.observe(std::nullopt, 720) == Action::Wait);
    assert(lost.observe(std::nullopt, 720) == Action::Wait);
    assert(lost.observe(settled, 720) == Action::Wait);
    assert(lost.observe(Icon { 759, 80, 140 }, 720) == Action::Select);

    Selection bottom({ 265, 569, 140 });
    assert(bottom.observe(std::nullopt, 720) == Action::Wait);
    assert(bottom.observe(std::nullopt, 720) == Action::SwipeUp);

    const Icon middle { 265, 350, 140 };
    Selection center(middle);
    assert(center.observe(std::nullopt, 720) == Action::Wait);
    assert(center.observe(std::nullopt, 720) == Action::Wait);
    assert(center.observe(middle, 720) == Action::Wait);
    assert(center.observe(Icon { 759, 350, 140 }, 720) == Action::Wait);
    assert(center.observe(Icon { 759, 351, 140 }, 720) == Action::Select);
}

int main()
{
    test_recipe_paging();
    test_recipe_selection();
    test_workshop_entrance();
    ByproductCheck check;
    check.record(4);
    assert(!check.needs_scan(4));
    assert(check.needs_scan(3));
    check.reset();
    check.record(2);
    assert(!check.needs_scan(3));
    assert(check.needs_scan(1));

    Plan p;
    p.recipes = {
        { "green", { 1, { { "white", 3 } } } },    { "blue", { 2, { { "green", 5 } } } },
        { "purple", { 3, { { "blue", 2 } } } },    { "other", { 3, { { "rock", 1 } } } },
        { "unlinked", { 3, { { "rock", 2 } } } },  { "gold", { 4, { { "purple", 2 }, { "other", 1 } } } },
        { "another", { 4, { { "purple", 1 } } } },
    };
    auto levels = gold_preset(p.recipes, 10);
    assert(levels.size() == 5 && levels.at("purple") == 20 && levels.at("other") == 10);
    assert(levels.at("unlinked") == 10 && gold_preset(p.recipes, 0).at("unlinked") == 0);
    p.levels = { { "unlinked", { levels.at("unlinked"), 0 } } };
    assert(p.next({ { "unlinked", 9 }, { "rock", 2 } }, { 3 }) == "unlinked");
    assert(!p.next({ { "unlinked", 10 }, { "rock", 2 } }, { 3 }));
    p.levels["rock"] = { 0, 1 };
    assert(!p.next({ { "unlinked", 9 }, { "rock", 2 } }, { 3 }));
    assert(levels.at("gold") == 10 && levels.at("another") == 10);

    p.levels = { { "blue", { 100, 0 } }, { "gold", { 10, 0 } } };
    const Counts stock { { "blue", 60 }, { "gold", 1 }, { "rock", 100 } };
    assert(p.order == Order::Gap && p.ranked(stock).front() == "blue");
    p.order = Order::High;
    assert(p.ranked(stock).front() == "gold");
    const Counts partial { { "blue", 60 }, { "green", 15 }, { "purple", 2 }, { "other", 1 } };
    Roster roster { { { "年", { 4, 3 }, 10 }, { "芳汀", { 1, 2 }, 6 } } };
    assert(p.next(partial, roster.available()) == "gold");
    assert(roster.candidates(4).front() == "年");
    assert(roster.candidates(2).front() == "芳汀");
    roster.selected(4, "年", 9);
    assert(p.next(partial, roster.available()) == "blue");
    assert(roster.candidates(3).front() == "年");
    roster.selected(2, "芳汀", 1);
    assert(!p.next(partial, roster.available()));
    roster.workers.push_back({ "白铁", { 3, 4 }, 24 });
    assert(roster.candidates(3).front() == "年");
    roster.selected(3, "白铁", 24);
    assert(roster.candidates(3).front() == "白铁");
    roster.selected(3, {}, 0);
    assert(roster.candidates(3).empty() && roster.candidates(4).front() == "白铁");
    p.order = Order::Gap;
    assert(p.ranked(stock).front() == "blue");
    p.order = Order::High;
    assert(p.ranked(stock).front() == "gold");
    p.order = Order::Low;
    assert(p.ranked(stock).front() == "blue");

    // 高级优先也要逐级保留原料，紫材料目标为零仍可按需合成中间材料。
    p.order = Order::High;
    p.levels = { { "gold", { 10, 0 } }, { "purple", { 0, 10 } }, { "blue", { 0, 30 } } };
    for (int purple : { 9, 10, 11, 12 }) {
        const int missing = 12 - purple;
        Counts inventory { { "purple", purple }, { "other", 1 }, { "blue", 30 + 2 * missing } };
        assert(p.can_consume(inventory, "gold") == (missing == 0));
        assert(p.next(inventory, { 3, 4 }) == (missing == 0 ? "gold" : "purple"));
        assert(p.next(inventory, { 4 }).has_value() == (missing == 0));
        std::vector<std::string> steps;
        assert(p.simulate("gold", inventory, steps));
        assert(static_cast<int>(steps.size()) == 1 + missing && steps.back() == "gold");
        assert(inventory.at("purple") == 10 && inventory.at("blue") == 30);
    }
    const Counts blocked { { "purple", 11 }, { "other", 1 }, { "blue", 31 }, { "rock", 1 } };
    assert(!p.can_consume(blocked, "gold") && !p.can_consume(blocked, "purple"));
    assert(!p.next(blocked, { 3, 4 }));
    p.levels["other"] = { 3, 0 };
    assert(p.next(blocked, { 3, 4 }) == "other");
    p.levels["another"] = { 1, 0 };
    assert(p.next(blocked, { 3, 4 }) == "another");
    assert(p.can_consume(blocked, "another"));
    p.order = Order::Low;
    assert(p.next(blocked, { 3, 4 }) == "other");
    assert(!p.can_consume(blocked, "gold"));

    p.levels = { { "gold", { 10, 0 } }, { "white", { 0, 30 } } };
    const std::set<int> all { 1, 2, 3, 4 };
    assert(!p.ranked({ { "gold", 9 } }).empty());
    assert(p.ranked({ { "gold", 10 } }).empty());
    assert(!p.ranked({ { "gold", 9 } }).empty());
    assert(!p.next({ { "white", 89 }, { "rock", 1 } }, all));
    assert(!p.next({ { "white", 90 } }, all));
    const Counts chain { { "white", 90 }, { "other", 1 } };
    assert(p.next(chain, all) == "green");
    assert(!p.next(chain, { 3, 4 }));
    assert(!p.next(chain, { 1, 2, 4 }));
    assert(!p.next(chain, { 1, 2, 3 }));
    assert(!p.next(stock, { 3 }, true));
    p.levels["purple"] = { 20, 0 };
    assert(p.next({ { "purple", 12 }, { "blue", 2 } }, { 3 }, true) == "purple");
    assert(!p.next(chain, all, true));
    p.levels["purple"].target = 0;
    assert(!p.next(stock, { 3 }, true));

    p.levels["green"] = { 0, 30 };
    assert(p.candidates({ { "white", 32 } }, 0).empty());
    assert(p.candidates({ { "white", 33 } }, 0).front() == "green");
    assert(p.candidates({ { "green", 34 } }, 1).empty());
    assert(p.candidates({ { "green", 35 } }, 1).front() == "blue");
    p.levels["green"].reserve = 40;
    assert(p.candidates({ { "green", 44 } }, 1).empty());
    assert(p.candidates({ { "green", 45 } }, 1).front() == "blue");
    constexpr std::array<bool, 3> all_fillers { true, true, true };
    // 与逐份轮换的用量相同，成批加工只需各选配方一次。
    const auto full = plan_fillers(5, 24, all_fillers, 0, 24);
    assert((full.batches == std::array { 6, 5, 4 }));
    const auto near = plan_fillers(23, 24, all_fillers, 0, 24);
    assert((near.batches == std::array { 3, 3, 2 }));
    assert((plan_fillers(34, 12, all_fillers, 1, 24).batches == std::array { 0, 1, 0 }));
    assert((plan_fillers(35, 12, all_fillers, 1, 24).batches == std::array { 1, 0, 0 }));
    assert((plan_fillers(35, 12, { false, true, true }, 1, 24).batches == std::array { 0, 0, 0 }));
    assert((plan_fillers(34, 12, { true, false, true }, 1, 24).batches == std::array { 0, 0, 1 }));
    assert((plan_fillers(0, 24, { false, false, true }, 0, 24).batches == std::array { 0, 0, 12 }));
    assert((plan_fillers(0, 24, { true, false, false }, 0, 24).batches == std::array { 24, 0, 0 }));
    assert((plan_fillers(0, 24, all_fillers, 0, 2).batches == std::array { 1, 1, 0 }));
    assert(filler_capacity(34, 2, 2) == 1 && filler_capacity(35, 1, 1) == 1);
    assert(!filler_capacity(35, 24, 2) && !filler_capacity(36, 24, 1) && !filler_capacity(-1, 24, 1));
    assert(!filler_capacity(0, 25, 1) && !filler_capacity(0, 24, 4) && !filler_capacity(0, 24, 0));
    assert(ingredient_capacity(47, 50, 30, 3) == 5 && ingredient_capacity(50, 47, 30, 3) == 5);
    assert(ingredient_capacity(46, 45, 30, 5) == 3 && ingredient_capacity(35, 34, 30, 5) == 0);
    assert(ingredient_capacity(35, 35, 30, 5) == 1 && ingredient_capacity(30, 30, 30, 3) == 0);
    assert(ingredient_capacity(100, -1, 30, 3) == 0 && ingredient_capacity(100, 100, 30, 0) == 0);
    assert(valid_filler_result(23, 24, 2, 6, 35, 12));
    assert(valid_filler_result(23, 24, 2, 6, 23, 12));
    assert(valid_filler_result(23, 24, 2, 6, 29, 12));
    assert(!valid_filler_result(23, 24, 2, 6, 30, 12));
    assert(!valid_filler_result(23, 24, 2, 6, 35, 13));
    assert(!valid_filler_result(23, 24, 2, 6, 21, 12));
    assert(!valid_filler_result(23, 24, 2, 7, 35, 10));
    assert(!valid_filler_result(35, 24, 1, 1, 37, 23));
    // 枚举所有心情、因果、垫刀开关和起始顺序，验证最坏情况下不越过 36。
    for (int karma = 0; karma < 40; ++karma) {
        for (int mood = 0; mood <= 24; ++mood) {
            for (int mask = 0; mask < 8; ++mask) {
                const std::array enabled { (mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0 };
                for (int first = 0; first < 3; ++first) {
                    for (int limit = 0; limit <= 24; ++limit) {
                        const auto round = plan_fillers(karma, mood, enabled, first, limit);
                        int budget = std::max(0, std::min(mood, 36 - karma));
                        int left = limit;
                        assert(round.next >= 0 && round.next < 3);
                        for (int type = 0; type < 3; ++type) {
                            const int units = round.batches[type];
                            assert(units >= 0 && (enabled[type] || units == 0));
                            budget -= units * (type == 0 ? 1 : 2);
                            left -= units;
                        }
                        assert(left >= 0 && budget >= 0);
                        assert(left == 0 || budget == 0 || mask == 0 || (budget == 1 && !enabled[0]));
                    }
                }
            }
        }
    }

    p.recipes["green"] = { 1, { { "gold", 1 } } };
    assert(!p.next({ { "rock", 1 } }, all));
    std::cout << "Workshop planner tests passed\n";
}
