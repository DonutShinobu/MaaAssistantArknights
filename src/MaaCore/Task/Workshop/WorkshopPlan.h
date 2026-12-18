#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace asst::workshop
{
using Counts = std::map<std::string, int>;

struct Recipe
{
    int rarity = 0;
    Counts inputs;
};

using Book = std::map<std::string, Recipe>;

struct Level
{
    int trigger = 0;
    int target = 0;
    int reserve = 0;
};
enum class Order
{
    Ratio,
    Gap,
    High,
    Low
};

inline int count(const Counts& items, const std::string& id)
{
    const auto it = items.find(id);
    return it == items.end() ? 0 : it->second;
}

// 单次金材料配方的最大用量决定紫材料水位，配方之间不累加。
inline Counts gold_preset(const Book& book, int target)
{
    Counts levels;
    for (const auto& [id, recipe] : book) {
        if (recipe.rarity != 4) {
            continue;
        }
        levels[id] = target;
        for (const auto& [input, amount] : recipe.inputs) {
            if (book.contains(input) && book.at(input).rarity == 3) {
                levels[input] = std::max(levels[input], amount * target);
            }
        }
    }
    return levels;
}

// 副产品不会体现在主配方的扣减里。下一步可能用到它时先同步实际库存。
struct ByproductCheck
{
    int highest = 0;

    void record(int rarity) { highest = std::max(highest, rarity); }

    bool needs_scan(int next_rarity) const { return next_rarity < highest; }

    void reset() { highest = 0; }
};

struct Plan
{
    Book recipes;
    std::map<std::string, Level> levels;
    std::set<std::string> active;
    Order order = Order::Ratio;

    int reserve(const std::string& id) const { return levels.contains(id) ? levels.at(id).reserve : 0; }

    // 触发后保持目标，避免补一件刚好越过触发线便停下。
    std::vector<std::string> ranked(const Counts& stock)
    {
        std::vector<std::string> ids;
        for (const auto& [id, level] : levels) {
            int have = count(stock, id);
            if (have >= level.target) {
                active.erase(id);
                continue;
            }
            if (have < level.trigger) {
                active.insert(id);
            }
            if (active.contains(id)) {
                ids.emplace_back(id);
            }
        }
        std::ranges::sort(ids, [&](const std::string& a, const std::string& b) {
            int ra = recipes.at(a).rarity;
            int rb = recipes.at(b).rarity;
            if ((order == Order::High || order == Order::Low) && ra != rb) {
                return order == Order::High ? ra > rb : ra < rb;
            }
            int x = count(stock, a), y = count(stock, b);
            int ta = levels.at(a).target, tb = levels.at(b).target;
            if (order == Order::Gap && ta - x != tb - y) {
                return ta - x > tb - y;
            }
            if (x * tb != y * ta) {
                return x * tb < y * ta;
            }
            return a < b;
        });
        return ids;
    }

    // 先在副本上试算完整的一份。后续原料不可得时不会浪费前面准备的中间材料。
    bool simulate(const std::string& id, Counts& stock, std::vector<std::string>& steps, int depth = 0) const
    {
        if (depth > 4 || !recipes.contains(id) || steps.size() >= 512) {
            return false;
        }
        const auto& formula = recipes.at(id);
        if (formula.inputs.empty()) {
            return false;
        }
        for (const auto& [input, amount] : formula.inputs) {
            if (amount <= 0 || amount > 10) {
                return false;
            }
            while (stock[input] < amount + reserve(input)) {
                if (!recipes.contains(input) || recipes.at(input).rarity >= formula.rarity ||
                    !simulate(input, stock, steps, depth + 1)) {
                    return false;
                }
            }
            stock[input] -= amount;
        }
        ++stock[id];
        steps.emplace_back(id);
        return true;
    }

    // 每次只提交第一步，完成后根据新库存重排。
    std::optional<std::string> next(const Counts& stock, bool purple_only = false, int mood_budget = 24)
    {
        for (const auto& id : ranked(stock)) {
            const auto& recipe = recipes.at(id);
            if (purple_only && recipe.rarity != 3) {
                continue;
            }
            auto copy = stock;
            std::vector<std::string> steps;
            if (simulate(id, copy, steps) && (!purple_only || steps.size() == 1) &&
                (1 << (recipes.at(steps.front()).rarity - 1)) <= mood_budget) {
                return steps.front();
            }
        }
        return std::nullopt;
    }

    std::vector<std::string> candidates(const Counts& stock, int input_rarity, int floor) const
    {
        std::vector<std::string> result;
        for (const auto& [id, recipe] : recipes) {
            if (recipe.rarity != input_rarity + 1 || recipe.inputs.size() != 1) {
                continue;
            }
            const auto& [input, amount] = *recipe.inputs.begin();
            if (count(stock, input) - amount >= std::max(floor, reserve(input))) {
                result.emplace_back(id);
            }
        }
        std::ranges::sort(result, [&](const std::string& a, const std::string& b) {
            return count(stock, recipes.at(a).inputs.begin()->first) >
                   count(stock, recipes.at(b).inputs.begin()->first);
        });
        return result;
    }
};

inline bool safe_filler(int karma, int cost)
{
    return karma >= 0 && karma < 36 && cost > 0 && cost <= 2 && karma + cost <= 36;
}
}
