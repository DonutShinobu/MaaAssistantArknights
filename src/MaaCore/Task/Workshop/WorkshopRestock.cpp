#include "Task/Interface/WorkshopRestockTask.h"

#include <array>
#include <charconv>
#include <ranges>

#include "Config/Miscellaneous/ItemConfig.h"
#include "Config/TemplResource.h"
#include "Controller/Controller.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Task/Infrast/InfrastProcessingTask.h"
#include "Task/Miscellaneous/DepotRecognitionTask.h"
#include "Task/ProcessTask.h"
#include "Task/Workshop/WorkshopPlan.h"
#include "Utils/Logger.hpp"
#include "Vision/Matcher.h"
#include "Vision/RegionOCRer.h"

namespace asst::workshop
{
constexpr std::string_view Deer = "九色鹿";
constexpr std::string_view Carbon = "3113";

class RestockProcess final : public DepotRecognitionTask
{
public:
    using DepotRecognitionTask::DepotRecognitionTask;

    bool configure(const json::value& params)
    {
        if (!params.is_object()) {
            return false;
        }
        for (const auto& [id, inputs] : ItemData.get_formulas()) {
            const int rarity = ItemData.get_item_rarity(id).value_or(-1);
            if (id.size() == 5 && (id.starts_with("30") || id.starts_with("31")) && rarity > 0 && rarity <= 4) {
                plan.recipes.emplace(id, Recipe { rarity, inputs });
            }
        }
        const int preset = params.get("gold_target", 0);
        const int order = params.get("order", static_cast<int>(Order::Gap));
        // 仅兼容旧调用方显式传入的限制。新任务不设加工份数上限。
        legacy_limit = params.get("limit", 0);
        const int floor = params.get("filler_reserve", 30);
        legacy_lmd_floor = params.get("lmd_reserve", 0);
        if (preset < 0 || preset > 999 || order < 0 || order > 3 || legacy_limit < 0 || floor < 0 || floor > 9999 ||
            legacy_lmd_floor < 0) {
            return false;
        }
        plan.order = order == 0 ? Order::Gap : static_cast<Order>(order);
        for (const auto& [id, target] : gold_preset(plan.recipes, preset)) {
            plan.levels[id] = { target, 0 };
        }
        if (auto overrides = params.find<json::object>("levels")) {
            for (const auto& [id, level] : *overrides) {
                if (!level.is_object() || !ItemData.get_item_rarity(id)) {
                    return false;
                }
                const int target = level.get("target", 0);
                const int reserve = level.get("reserve", 0);
                if (target < 0 || target > 9999 || reserve < 0 || reserve > 9999 ||
                    (target > 0 && !plan.recipes.contains(id))) {
                    return false;
                }
                plan.levels[id] = { target, reserve };
            }
        }
        dry = params.get("dry_run", true);
        deer = params.get("deer", false);
        fillers = { params.get("white", false), params.get("green", false), params.get("carbon", false) };
        // 常规递归也要遵守已启用垫材的保留量。
        if (deer) {
            for (const auto& [id, recipe] : plan.recipes) {
                if (recipe.rarity <= 2 && fillers[recipe.rarity - 1]) {
                    for (const auto& [input, amount] : recipe.inputs) {
                        auto& reserve = plan.levels[input].reserve;
                        reserve = std::max(reserve, floor);
                    }
                }
            }
        }
        if (auto queue = params.find<json::array>("operators")) {
            std::set<std::string> seen;
            for (const auto& entry : *queue) {
                Worker worker;
                if (entry.is_string()) {
                    // 旧版姓名队列不限制产物等级。
                    worker.name = entry.as_string();
                }
                else if (entry.is_object()) {
                    worker.name = entry.get("name", std::string {});
                    auto tiers = entry.find<json::array>("tiers");
                    if (!tiers) {
                        return false;
                    }
                    worker.tiers.clear();
                    for (const auto& tier : *tiers) {
                        if (!tier.is_number() || tier.as_integer() < 1 || tier.as_integer() > 4) {
                            return false;
                        }
                        worker.tiers.insert(tier.as_integer());
                    }
                }
                if (worker.name.empty() || worker.name == Deer || !seen.emplace(worker.name).second) {
                    return false;
                }
                roster.workers.emplace_back(std::move(worker));
            }
        }
        return (deer || !roster.available().empty()) && !plan.levels.empty();
    }

private:
    Plan plan;
    Counts stock;
    ByproductCheck byproducts;
    Roster roster;
    std::array<bool, 3> fillers {};
    bool dry = true;
    bool deer = false;
    int legacy_limit = 0;
    int legacy_lmd_floor = 0;
    int finished = 0;
    bool final_scan_done = false;
    int cursor = 0;
    std::string current;
    int current_mood = -1;
    std::string recipe_id;
    int karma = -1;

    void report(const std::string& state, const std::string& id = {}, const std::string& name = {})
    {
        LogInfo << "WorkshopRestock" << state << id << name << finished << "karma" << karma;
        auto info = basic_info_with_what("WorkshopRestock");
        info["details"] =
            json::object { { "state", state },      { "id", id },          { "material", ItemData.get_item_name(id) },
                           { "operator", name },    { "count", finished }, { "karma", karma },
                           { "mood", current_mood } };
        callback(AsstMsg::SubTaskExtraInfo, info);
    }

    bool scan()
    {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (need_exit() || !ProcessTask(*this, { "DepotBegin" }).run() || !DepotRecognitionTask::_run()) {
                return false;
            }
            if (m_conflicting_item.empty()) {
                break;
            }
            if (attempt != 0) {
                return false;
            }
            report("Rescan", m_conflicting_item);
        }
        stock.clear();
        byproducts.reset();
        for (const auto& [id, item] : m_all_items) {
            stock[id] = item.quantity;
        }
        return !need_exit() && stock.contains("4001") && std::ranges::any_of(stock, [](const auto& entry) {
            return entry.first.size() == 5 && entry.first.starts_with("30");
        });
    }

    static std::string read(const cv::Mat& img, const Rect& roi, bool digits = false)
    {
        RegionOCRer ocr(img, roi);
        ocr.set_bin_threshold(digits ? 173 : 205);
        ocr.set_bin_expansion(1);
        ocr.set_use_raw(true);
        const auto result = ocr.analyze();
        return result ? result->text : std::string {};
    }

    static int fraction(const cv::Mat& img, const Rect& roi, int denominator)
    {
        const std::string raw = read(img, roi, true);
        LogInfo << "Restock fraction" << raw << denominator;
        const auto slash = raw.find('/');
        if (slash == std::string::npos || raw.substr(slash + 1) != std::to_string(denominator)) {
            return -1;
        }
        int number = -1;
        const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + slash, number);
        return ec == std::errc {} && ptr == raw.data() + slash && number >= 0 ? number : -1;
    }

    static bool workshop(const cv::Mat& img)
    {
        Matcher flag(img);
        flag.set_task_info("MiniGame@MaterialSynthesis@Workshop");
        return flag.analyze().has_value();
    }

    bool read_operator(const cv::Mat& img, const std::string& expected)
    {
        const std::string name = read(img, { 29, 530, 193, 44 });
        int mood = fraction(img, { 147, 489, 63, 25 }, 24);
        int gauge = expected == Deer ? fraction(img, { 61, 192, 66, 29 }, 40) : -1;
        LogInfo << "Restock operator" << name << expected << mood << gauge;
        if (name != expected || mood < 0 || mood > 24 || (expected == Deer && (gauge < 0 || gauge >= 40))) {
            return false;
        }
        current = name;
        current_mood = mood;
        karma = gauge;
        return true;
    }

    static std::optional<Rect> match_item(const cv::Mat& img, const std::string& id, bool card)
    {
        const auto& icon = TemplResource::get_instance().get_templ(id);
        if (icon.empty()) {
            return std::nullopt;
        }
        const double scale = card ? 1.24 : 1.333;
        cv::Mat scaled;
        cv::resize(icon, scaled, cv::Size(), scale, scale, cv::INTER_LINEAR);
        Matcher match(img);
        match.set_mask_range(1, 255);
        match.set_templ(scaled);
        match.set_threshold(card ? 0.68 : 0.63);
        for (const int x : { 251, 745 }) {
            if (card) {
                match.set_roi({ 530, 396, 164, 156 });
            }
            else {
                match.set_roi({ x, 85, 172, 628 });
            }
            if (auto hit = match.analyze()) {
                LogInfo << "Restock match" << id << hit->score << hit->rect;
                return hit->rect;
            }
            if (card) {
                break;
            }
        }
        return std::nullopt;
    }

    bool choose_recipe(const std::string& id)
    {
        auto img = ctrler()->get_image();
        if (!workshop(img) || need_exit()) {
            return false;
        }
        if (recipe_id == id && match_item(img, id, true)) {
            return true;
        }
        if (!ctrler()->click(Point(610, 476)) || !sleep(650)) {
            return false;
        }
        // 切换到另一组再切回，将配方滚动条复位。只在列表有分类文字时发出点击。
        const bool carbon = id == Carbon;
        for (const int y : { carbon ? 221 : 130, carbon ? 130 : 221 }) {
            img = ctrler()->get_image();
            const auto tab = read(img, { 95, y - 26, 118, 52 });
            LogInfo << "Restock category" << y << tab;
            if (need_exit() || !tab.ends_with("材料") || !ctrler()->click(Point(136, y)) || !sleep(490)) {
                return false;
            }
        }
        for (int page = 0; page < 12 && !need_exit(); ++page) {
            img = ctrler()->get_image();
            if (match_item(img, id, false)) {
                // 滚动末端可能回弹，等待稳定后重新定位。配方卡片只点图标中心。
                for (int attempt = 0; attempt < 3 && !need_exit(); ++attempt) {
                    if (!sleep(300)) {
                        return false;
                    }
                    img = ctrler()->get_image();
                    if (workshop(img)) {
                        break;
                    }
                    const auto item = match_item(img, id, false);
                    if (!item) {
                        continue;
                    }
                    const Point center(item->x + item->width / 2, item->y + item->height / 2);
                    if (need_exit() || !ctrler()->click(center) || !sleep(900)) {
                        return false;
                    }
                    img = ctrler()->get_image();
                    if (workshop(img)) {
                        break;
                    }
                }
                if (!workshop(img) || !match_item(img, id, true)) {
                    return false;
                }
                recipe_id = id;
                return true;
            }
            if (carbon || !ctrler()->swipe(Point(667, 610), Point(667, 255), 705) || !sleep(830)) {
                break;
            }
        }
        return false;
    }

    static bool one_unit(const cv::Mat& img)
    {
        // 单件加工。黄字份数 1，在把任何点击交给确认按钮前校验。
        cv::Mat yellow;
        cv::inRange(img(cv::Rect(985, 327, 245, 82)), cv::Scalar(0, 165, 190), cv::Scalar(95, 255, 255), yellow);
        const auto bounds = cv::boundingRect(yellow);
        return bounds.height >= 45 && bounds.height <= 60 && bounds.width >= 14 && bounds.width <= 29;
    }

    enum class Result
    {
        Done,
        Unavailable,
        Failed
    };

    Result craft(const std::string& id, bool filler)
    {
        const bool carbon = id == Carbon;
        const int rank = carbon ? 2 : plan.recipes.at(id).rarity;
        const int cost = 1 << (rank - 1);
        const int lmd = carbon ? 0 : rank * 100;
        if ((!carbon && !plan.can_consume(stock, id)) || count(stock, "4001") - lmd < legacy_lmd_floor) {
            return Result::Unavailable;
        }
        const int before = karma;
        if (!choose_recipe(id) || need_exit()) {
            report("RecipeError", id, current);
            return Result::Failed;
        }
        const auto img = ctrler()->get_image();
        const auto name = current;
        if (!workshop(img) || !match_item(img, id, true) || !read_operator(img, name) ||
            (name == Deer && (before != karma || (filler ? !safe_filler(karma, cost) : karma < 36 || rank != 3)))) {
            report("Guard", id, name);
            return Result::Failed;
        }
        if (filler) {
            const auto input = carbon ? std::pair<std::string, int> { "3112", 3 }
                                      : std::pair<std::string, int>(*plan.recipes.at(id).inputs.begin());
            const int actual = fraction(img, { 540, 292, 143, 33 }, input.second);
            if (actual < 0) {
                report("Guard", id, name);
                return Result::Failed;
            }
            if (actual - input.second < (carbon ? 0 : plan.reserve(input.first))) {
                return Result::Unavailable;
            }
        }
        const auto shown = read(img, { 1138, 208, 71, 37 }, true);
        const int expected = cost + (name == "年" ? 2 : 0);
        LogInfo << "Restock expected mood cost" << expected << "shown" << shown;
        Matcher button(img);
        button.set_task_info("MiniGame@MaterialSynthesis@Start");
        const auto start = button.analyze();
        if (!start || current_mood < expected || !one_unit(img) ||
            ((name == Deer || name == "年") && shown != std::to_string(expected))) {
            report("Guard", id, name);
            return Result::Failed;
        }
        const int mood_before = current_mood;
        report("Craft", id, name);
        // 确认按钮只点击一次。网络超时或结算页不明时绝不重放。
        if (need_exit() || !ctrler()->click(Point(1100, 632)) || !sleep(2850)) {
            return Result::Failed;
        }
        ProcessTask obtain(*this, { "MiniGame@MaterialSynthesis@Obtain" });
        obtain.set_retry_times(8);
        if (!obtain.run() || need_exit()) {
            report("Uncertain", id, name);
            return Result::Failed;
        }
        ++finished;
        ++stock[id];
        stock["4001"] -= lmd;
        if (!carbon) {
            byproducts.record(rank);
            for (const auto& [input, n] : plan.recipes.at(id).inputs) {
                stock[input] -= n;
            }
        }
        const auto after = ctrler()->get_image();
        if (!workshop(after) || !read_operator(after, name) || (name == Deer && current_mood >= mood_before)) {
            report("Guard", id, name);
            return Result::Failed;
        }
        report("Done", id, name);
        return Result::Done;
    }

    bool can_continue() const { return !need_exit() && (legacy_limit == 0 || finished < legacy_limit); }

    bool run_deer(InfrastProcessingTask& processing)
    {
        if (!plan.next(stock, { 3 }, true)) {
            return true;
        }
        const auto selected = processing.select_restock_operator({ std::string(Deer) }, 1);
        if (!selected) {
            report("Unavailable", {}, std::string(Deer));
            return workshop(ctrler()->get_image());
        }
        if (!read_operator(ctrler()->get_image(), *selected)) {
            report("Guard", {}, *selected);
            return false;
        }
        report("DeerLog", {}, current);
        cursor = karma == 34 ? 1 : 0;
        while (can_continue()) {
            const auto purple = plan.next(stock, { 3 }, true);
            if (!purple || current_mood < 1) {
                break;
            }
            if (karma >= 36) {
                if (current_mood < 4) {
                    break;
                }
                const auto result = craft(*purple, false);
                if (result != Result::Done) {
                    return result == Result::Unavailable;
                }
                report("DeerLog", {}, current);
                continue;
            }

            bool worked = false;
            for (int n = 0; n < 3 && !worked; ++n) {
                const int type = cursor++ % 3;
                const int cost = type == 0 ? 1 : 2;
                if (!fillers[type] || current_mood < cost || !safe_filler(karma, cost)) {
                    continue;
                }
                auto choices =
                    type == 2 ? std::vector<std::string> { std::string(Carbon) } : plan.candidates(stock, type);
                for (const auto& choice : choices) {
                    const auto result = craft(choice, true);
                    if (result == Result::Failed) {
                        return false;
                    }
                    if (result == Result::Done) {
                        worked = true;
                        break;
                    }
                }
            }
            if (worked) {
                report("DeerLog", {}, current);
            }
            if (!worked) {
                break;
            }
        }
        return !need_exit();
    }

    bool run_queue(InfrastProcessingTask& processing)
    {
        current.clear();
        while (can_continue()) {
            const auto next = plan.next(stock, roster.available());
            if (!next) {
                break;
            }
            const int tier = plan.recipes.at(*next).rarity;
            if (byproducts.needs_scan(tier)) {
                if (!scan()) {
                    report("ScanError");
                    return false;
                }
                if (!plan.next(stock, roster.available())) {
                    final_scan_done = true;
                    return true;
                }
                recipe_id.clear();
                if (!processing.open_workshop()) {
                    report("NavigationError");
                    return false;
                }
                continue;
            }
            const auto names = roster.candidates(tier);
            if (names.empty()) {
                break;
            }
            if (names.front() != current) {
                const auto selected = processing.select_restock_operator(names, 1 << (tier - 1));
                if (!selected) {
                    report("Unavailable", *next);
                    if (need_exit() || !workshop(ctrler()->get_image())) {
                        return false;
                    }
                    roster.selected(tier, {}, 0);
                    current.clear();
                    continue;
                }
                if (!read_operator(ctrler()->get_image(), *selected)) {
                    report("Guard", *next, *selected);
                    return false;
                }
                roster.selected(tier, current, current_mood);
                continue;
            }
            const auto result = craft(*next, false);
            if (result != Result::Done) {
                return result == Result::Unavailable;
            }
            roster.selected(tier, current, current_mood);
        }
        return !need_exit();
    }

    bool _run() override
    {
        if (!scan()) {
            report("ScanError");
            return false;
        }
        if (dry) {
            for (const auto& id : plan.ranked(stock)) {
                auto info = basic_info_with_what("WorkshopRestock");
                info["details"] = json::object { { "state", "Preview" },
                                                 { "material", ItemData.get_item_name(id) },
                                                 { "count", count(stock, id) },
                                                 { "target", plan.levels.at(id).target } };
                callback(AsstMsg::SubTaskExtraInfo, info);
            }
        }
        auto first = deer ? plan.next(stock, { 3 }, true) : std::nullopt;
        if (!first) {
            first = plan.next(stock, roster.available());
        }
        if (!first) {
            report(plan.ranked(stock).empty() ? "Satisfied" : "Blocked");
            return true;
        }
        report("Plan", *first);
        if (dry) {
            return true;
        }
        InfrastProcessingTask processing(m_callback, m_inst, m_task_chain);
        processing.set_task_id(m_task_id);
        if (!processing.open_workshop()) {
            report("NavigationError");
            return false;
        }
        const bool ok = (!deer || run_deer(processing)) && run_queue(processing);
        if (need_exit()) {
            return false;
        }
        if (!ok) {
            save_img(utils::path("debug") / utils::path("restock"), false);
            return false;
        }
        // 从仓库重新读取实际结算结果，包含随机副产物。
        if (!final_scan_done && !scan()) {
            report("ScanError");
            return false;
        }
        report(plan.ranked(stock).empty() ? "Satisfied" : "Stopped");
        return true;
    }
};
}

bool asst::WorkshopRestockTask::set_params(const json::value& params)
{
    if (m_running || !m_subtasks.empty()) {
        return false;
    }
    auto task = std::make_shared<workshop::RestockProcess>(m_callback, m_inst, TaskType);
    if (!task->configure(params)) {
        return false;
    }
    task->set_retry_times(0);
    m_subtasks.emplace_back(task);
    return true;
}
