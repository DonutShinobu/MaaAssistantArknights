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
    int target = 0;
    int reserve = 0;
};
enum class Order
{
    Gap = 1,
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
        if (recipe.rarity == 3 && !recipe.inputs.empty()) {
            // 没有上位金配方的紫材料也按每份用 1 个备货，保留已计算的更高需求。
            levels.try_emplace(id, target);
        }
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

struct Worker
{
    std::string name;
    std::set<int> tiers { 1, 2, 3, 4 };
    int mood = 24;

    bool can_craft(int rarity) const
    {
        return tiers.contains(rarity) && mood >= (1 << (rarity - 1)) + (name == "年" ? 2 : 0);
    }
};

struct Roster
{
    std::vector<Worker> workers;

    std::set<int> available() const
    {
        std::set<int> tiers;
        for (const auto& worker : workers) {
            for (int tier : worker.tiers) {
                if (worker.can_craft(tier)) {
                    tiers.insert(tier);
                }
            }
        }
        return tiers;
    }

    std::vector<std::string> candidates(int tier) const
    {
        std::vector<std::string> names;
        for (const auto& worker : workers) {
            if (worker.can_craft(tier)) {
                names.emplace_back(worker.name);
            }
        }
        return names;
    }

    // 本轮只跳过未选中干员的当前品级。其余品级仍可能有足够心情。
    void selected(int tier, const std::string& name, int mood)
    {
        for (auto& worker : workers) {
            if (worker.name == name) {
                worker.mood = mood;
                break;
            }
            worker.tiers.erase(tier);
        }
    }
};

struct Plan
{
    Book recipes;
    std::map<std::string, Level> levels;
    Order order = Order::Gap;

    int reserve(const std::string& id) const { return levels.contains(id) ? levels.at(id).reserve : 0; }

    std::vector<std::string> ranked(const Counts& stock) const
    {
        std::vector<std::string> ids;
        for (const auto& [id, level] : levels) {
            if (count(stock, id) < level.target) {
                ids.emplace_back(id);
            }
        }
        std::ranges::sort(ids, [&](const std::string& a, const std::string& b) {
            int ra = recipes.at(a).rarity;
            int rb = recipes.at(b).rarity;
            if ((order == Order::High || order == Order::Low) && ra != rb) {
                return order == Order::High ? ra > rb : ra < rb;
            }
            const int gap_a = levels.at(a).target - count(stock, a);
            const int gap_b = levels.at(b).target - count(stock, b);
            if (gap_a != gap_b) {
                return gap_a > gap_b;
            }
            return a < b;
        });
        return ids;
    }

    // 交付加工前再检查一次本步原料。刚好剩下最低水位时允许加工。
    bool can_consume(const Counts& stock, const std::string& id) const
    {
        const auto recipe = recipes.find(id);
        return recipe != recipes.end() && !recipe->second.inputs.empty() &&
               std::ranges::all_of(recipe->second.inputs, [&](const auto& input) {
                   return count(stock, input.first) - input.second >= reserve(input.first);
               });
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

    // 每次只提交第一步。整条配方均须有允许的干员，九色鹿只做可直接加工的紫材料。
    std::optional<std::string> next(const Counts& stock, const std::set<int>& tiers, bool direct_only = false) const
    {
        for (const auto& id : ranked(stock)) {
            if (!tiers.contains(recipes.at(id).rarity)) {
                continue;
            }
            auto copy = stock;
            std::vector<std::string> steps;
            if (simulate(id, copy, steps) && (!direct_only || steps.size() == 1) &&
                std::ranges::all_of(steps, [&](const auto& step) { return tiers.contains(recipes.at(step).rarity); })) {
                return steps.front();
            }
        }
        return std::nullopt;
    }

    std::vector<std::string> candidates(const Counts& stock, int input_rarity) const
    {
        std::vector<std::string> result;
        for (const auto& [id, recipe] : recipes) {
            if (recipe.rarity != input_rarity + 1 || recipe.inputs.size() != 1) {
                continue;
            }
            const auto& [input, amount] = *recipe.inputs.begin();
            if (count(stock, input) - amount >= reserve(input)) {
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
