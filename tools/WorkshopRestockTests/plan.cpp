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
        { "green", { 1, { { "white", 3 } } } },
        { "blue", { 2, { { "green", 5 } } } },
        { "purple", { 3, { { "blue", 2 } } } },
        { "other", { 3, { { "rock", 1 } } } },
        { "gold", { 4, { { "purple", 2 }, { "other", 1 } } } },
        { "another", { 4, { { "purple", 1 } } } },
    };
    auto levels = gold_preset(p.recipes, 10);
    assert(levels.size() == 4 && levels.at("purple") == 20 && levels.at("other") == 10);
    assert(levels.at("gold") == 10 && levels.at("another") == 10);

    p.levels = { { "blue", { 100, 100, 0 } }, { "gold", { 10, 10, 0 } } };
    const Counts stock { { "blue", 60 }, { "gold", 1 }, { "rock", 100 } };
    p.order = Order::Ratio;
    assert(p.ranked(stock).front() == "gold");
    const Counts partial { { "blue", 60 }, { "green", 15 }, { "purple", 2 }, { "other", 1 } };
    assert(p.next(partial, false, 8) == "gold");
    assert(p.next(partial, false, 6) == "blue");
    assert(!p.next(partial, false, 1));
    p.order = Order::Gap;
    assert(p.ranked(stock).front() == "blue");
    p.order = Order::High;
    assert(p.ranked(stock).front() == "gold");
    p.order = Order::Low;
    assert(p.ranked(stock).front() == "blue");

    p.levels = { { "gold", { 5, 10, 0 } }, { "white", { 0, 0, 30 } } };
    p.active.clear();
    assert(p.ranked({ { "gold", 5 } }).empty());
    assert(!p.ranked({ { "gold", 4 } }).empty());
    assert(!p.ranked({ { "gold", 9 } }).empty());
    assert(p.ranked({ { "gold", 10 } }).empty());
    assert(p.ranked({ { "gold", 9 } }).empty());
    assert(!p.next({ { "white", 89 }, { "rock", 1 } }));
    assert(!p.next({ { "white", 90 } }));
    assert(p.next({ { "white", 90 }, { "other", 1 } }) == "green");
    assert(!p.next(stock, true));

    assert(p.candidates({ { "white", 32 } }, 0, 30).empty());
    assert(p.candidates({ { "white", 33 } }, 0, 30).front() == "green");
    assert(p.candidates({ { "green", 34 } }, 1, 30).empty());
    assert(p.candidates({ { "green", 35 } }, 1, 30).front() == "blue");
    assert(safe_filler(34, 2) && safe_filler(35, 1));
    assert(!safe_filler(35, 2) && !safe_filler(36, 1) && !safe_filler(-1, 1));

    p.recipes["green"] = { 1, { { "gold", 1 } } };
    assert(!p.next({ { "rock", 1 } }));
    std::cout << "Workshop planner tests passed\n";
}
