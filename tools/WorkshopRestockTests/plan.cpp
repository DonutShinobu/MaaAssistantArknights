#include "Task/Workshop/WorkshopPlan.h"

#include <cassert>
#include <iostream>

using namespace asst::workshop;

int main()
{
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
    assert(safe_filler(34, 2) && safe_filler(35, 1));
    assert(!safe_filler(35, 2) && !safe_filler(36, 1) && !safe_filler(-1, 1));

    p.recipes["green"] = { 1, { { "gold", 1 } } };
    assert(!p.next({ { "rock", 1 } }, all));
    std::cout << "Workshop planner tests passed\n";
}
