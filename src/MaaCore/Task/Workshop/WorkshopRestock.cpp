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
#include "Task/Workshop/RecipeSelection.h"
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
    std::string current;
    int current_mood = -1;
    std::string recipe_id;
    int karma = -1;

    void report(const std::string& state, const std::string& id = {}, const std::string& name = {}, int batch = 1)
    {
        LogInfo << "WorkshopRestock" << state << id << name << finished << "karma" << karma << "batch" << batch;
        auto info = basic_info_with_what("WorkshopRestock");
        info["details"] =
            json::object { { "state", state },       { "id", id },          { "material", ItemData.get_item_name(id) },
                           { "operator", name },     { "count", finished }, { "karma", karma },
                           { "mood", current_mood }, { "batch", batch } };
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
        if (icon.empty() || img.empty()) {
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
                match.set_roi({ x, RecipeListTop, 172, img.rows - RecipeListTop });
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

    // 只有 ｢序列｣ 为当前排序且箭头方向明确时才翻转。其他排序沿用原来的逐页查找。
    static std::optional<bool> reverse_sequence(const cv::Mat& img)
    {
        cv::Mat arrow;
        cv::inRange(img(cv::Rect(1028, 45, 33, 17)), cv::Scalar(165, 100, 0), cv::Scalar(255, 232, 90), arrow);
        const int pixels = cv::countNonZero(arrow);
        if (pixels < 30 || pixels > 100) {
            return std::nullopt;
        }
        const int top = cv::countNonZero(arrow(cv::Rect(12, 0, 9, 6)));
        const int bottom = cv::countNonZero(arrow(cv::Rect(12, 9, 9, 6)));
        if (top >= 9 && bottom <= 3) {
            return false;
        }
        if (bottom >= 9 && top <= 3) {
            return true;
        }
        return std::nullopt;
    }

    // 未识别到标签时不能假定当前分类，也不能点击。
    static std::optional<bool> recipe_tab_selected(const cv::Mat& img, int y)
    {
        const Rect roi { 95, y - 26, 118, 52 };
        if (img.empty() || workshop(img) || read(img, roi) != (y == 130 ? "基建材料" : "精英材料")) {
            return std::nullopt;
        }
        cv::Mat light;
        cv::inRange(
            img(cv::Rect(roi.x, roi.y, roi.width, roi.height)),
            cv::Scalar(195, 195, 195),
            cv::Scalar(255, 255, 255),
            light);
        // 选中时为浅底深字，未选中时为深底浅字。
        return cv::countNonZero(light) > roi.width * roi.height / 3;
    }

    // 每个标签最多点一次，已经选中时直接复用。只重读画面，不在转场时盲点。
    bool select_recipe_tab(int y)
    {
        bool clicked = false;
        for (int attempt = 0; attempt < 16 && !need_exit(); ++attempt) {
            if (const auto selected = recipe_tab_selected(ctrler()->get_image(), y)) {
                if (*selected) {
                    LogInfo << "Restock category" << y << "attempt" << attempt;
                    return true;
                }
                if (!clicked) {
                    if (need_exit() || !ctrler()->click(Point(136, y)) || !sleep(400)) {
                        return false;
                    }
                    clicked = true;
                    continue;
                }
            }
            if (!sleep(250)) {
                return false;
            }
        }
        LogWarn << "Restock category not ready" << y << "clicked" << clicked;
        return false;
    }

    std::optional<Rect> locate_recipe(const std::string& id, const Rect& first)
    {
        using Selection = RecipeSelection<Rect>;
        Selection selection(first);
        int delay = 300;
        for (int attempt = 0; attempt < 7 && !need_exit(); ++attempt) {
            if (!sleep(delay)) {
                return std::nullopt;
            }
            delay = 150;
            const auto img = ctrler()->get_image();
            if (img.empty() || workshop(img) || need_exit()) {
                return std::nullopt;
            }
            const auto item = match_item(img, id, false);
            const auto action = selection.observe(item, img.rows);
            if (action == Selection::Action::Select) {
                return item;
            }
            if (action == Selection::Action::Wait) {
                continue;
            }

            // 确认仍在对应分类才微调滚动条。此处不切换分类，也不重试任何点击。
            if (!recipe_tab_selected(img, id == Carbon ? 130 : 221).value_or(false) || need_exit()) {
                return std::nullopt;
            }
            const int dy = action == Selection::Action::SwipeDown ? 120 : -120;
            LogInfo << __FUNCTION__ << "adjust recipe list" << id << dy;
            if (!ctrler()->swipe(Point(667, 400), Point(667, 400 + dy), 510)) {
                return std::nullopt;
            }
            delay = 650;
        }
        LogWarn << __FUNCTION__ << "recipe not stable" << id;
        return std::nullopt;
    }

    // 在新画面中找到上一页边缘的完整图标高度，确认两次查找之间没有漏掉一行。
    static std::optional<int> recipe_advance(const cv::Mat& previous, const cv::Mat& img, bool down)
    {
        constexpr int IconHeight = 140;
        if (previous.empty() || previous.size() != img.size()) {
            return std::nullopt;
        }
        const cv::Rect column(251, RecipeListTop, 172, img.rows - RecipeListTop);
        const int edge = down ? 0 : column.height - IconHeight;
        const auto strip = previous(column).rowRange(edge, edge + IconHeight);
        cv::Mat scores;
        cv::matchTemplate(img(column), strip, scores, cv::TM_CCOEFF_NORMED);
        double score = 0;
        cv::Point match;
        cv::minMaxLoc(scores, nullptr, &score, nullptr, &match);
        if (score < 0.85) {
            return std::nullopt;
        }
        return std::abs(match.y - edge);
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
        if (!ctrler()->click(Point(610, 476)) || !sleep(500)) {
            return false;
        }
        // 切换到另一组再切回，将配方滚动条复位。只在列表有分类文字时发出点击。
        const bool carbon = id == Carbon;
        for (const int y : { carbon ? 221 : 130, carbon ? 130 : 221 }) {
            if (!select_recipe_tab(y)) {
                return false;
            }
        }
        RecipePager pager;
        cv::Mat previous;
        int dy = 0;
        while (!need_exit()) {
            img = ctrler()->get_image();
            if (img.empty() || workshop(img)) {
                return false;
            }
            if (previous.empty()) {
                // 垫刀时从低阶配方开始找，碳和常规加工仍从默认方向开始。
                const bool reverse = current == Deer && !carbon && plan.recipes.at(id).rarity <= 2;
                if (const auto direction = reverse_sequence(img); direction && *direction != reverse) {
                    if (need_exit() || !ctrler()->click(Point(1044, 40)) || !sleep(490)) {
                        return false;
                    }
                    img = ctrler()->get_image();
                    if (img.empty() || workshop(img)) {
                        return false;
                    }
                }
            }
            if (const auto first = match_item(img, id, false)) {
                const auto item = locate_recipe(id, *first);
                if (!item || need_exit()) {
                    return false;
                }
                const Point center(item->x + item->width / 2, item->y + item->height / 2);
                if (!ctrler()->click(center) || !sleep(700)) {
                    return false;
                }
                // 返回加工站也可能有延迟。先等界面切换，再核对目标配方。
                for (int frame = 0; frame < 12 && !need_exit(); ++frame) {
                    img = ctrler()->get_image();
                    if (workshop(img) && match_item(img, id, true)) {
                        recipe_id = id;
                        return true;
                    }
                    if (!sleep(250)) {
                        return false;
                    }
                }
                return false;
            }
            // 只在原来的分类内翻页。回看只改变滚动方向，不重放配方点击或加工确认。
            if (!recipe_tab_selected(img, carbon ? 130 : 221).value_or(false) || need_exit()) {
                return false;
            }
            const auto advance = recipe_advance(previous, img, dy > 0);
            dy = pager.next_swipe(advance);
            LogInfo << __FUNCTION__ << "recipe page" << id << "advance" << advance.value_or(-1) << "swipe" << dy;
            if (dy == 0) {
                break;
            }
            previous = img;
            const int start = dy < 0 ? 610 : 160;
            if (need_exit() || !ctrler()->swipe(Point(667, start), Point(667, start + dy), 705) || !sleep(830)) {
                return false;
            }
        }
        return false;
    }

    static bool one_unit(const cv::Mat& img)
    {
        // 单件时额外检查黄字 1 的宽度。多件还须核对原料用量和总心情。
        cv::Mat yellow;
        cv::inRange(img(cv::Rect(985, 327, 245, 82)), cv::Scalar(0, 165, 190), cv::Scalar(95, 255, 255), yellow);
        const auto bounds = cv::boundingRect(yellow);
        return bounds.height >= 45 && bounds.height <= 60 && bounds.width >= 14 && bounds.width <= 29;
    }

    bool set_batch(cv::Mat& img, int units)
    {
        if (units < 2 || units > MaxMood || !one_unit(img)) {
            return false;
        }
        Matcher plus(img);
        plus.set_task_info("MiniGame@MaterialSynthesis@Increase");
        const auto button = plus.analyze();
        if (!button) {
            return false;
        }
        const auto& rect = button->rect;
        const Point center(rect.x + rect.width / 2, rect.y + rect.height / 2);
        for (int i = 1; i < units; ++i) {
            if (need_exit() || !ctrler()->click(center) || !sleep(180)) {
                return false;
            }
        }
        if (!sleep(230)) {
            return false;
        }
        // 份数可能晚于触摸事件更新。只等目标数字出现，不补点加号。
        for (int frame = 0; frame < 6 && !need_exit(); ++frame) {
            img = ctrler()->get_image();
            if (workshop(img) && read(img, { 985, 327, 245, 82 }, true) == std::to_string(units)) {
                return true;
            }
            if (!sleep(200)) {
                return false;
            }
        }
        return false;
    }

    // 0 表示库存不足。无法核实游戏界面时返回空值，本轮停止加工。
    std::optional<int> prepare_filler(cv::Mat& img, const std::string& id, int cost, int requested)
    {
        const bool carbon = id == Carbon;
        const int capacity = filler_capacity(karma, current_mood, cost);
        if (current != Deer || capacity == 0 || (!carbon && plan.recipes.at(id).inputs.size() != 1)) {
            return std::nullopt;
        }
        const auto unchanged = [&, before = karma, mood = current_mood]() {
            return workshop(img) && match_item(img, id, true) && read_operator(img, std::string(Deer)) &&
                   karma == before && current_mood == mood;
        };
        // 如果上一批仍保留份数，只在确认加工页和减少按钮后重置为最少。
        if (!one_unit(img)) {
            Matcher minus(img);
            minus.set_task_info("MiniGame@MaterialSynthesis@Decrease");
            if (!minus.analyze() || need_exit() || !ctrler()->click(Point(1209, 478)) || !sleep(450)) {
                return std::nullopt;
            }
            img = ctrler()->get_image();
            if (!unchanged() || !one_unit(img)) {
                return std::nullopt;
            }
        }

        const auto input = carbon ? std::pair<std::string, int> { "3112", 3 }
                                  : std::pair<std::string, int>(*plan.recipes.at(id).inputs.begin());
        const Rect ingredient { 540, 292, 143, 33 };
        const int actual = fraction(img, ingredient, input.second);
        if (actual < 0) {
            return std::nullopt;
        }
        // 碳不在仓库识别的精英材料页，直接采用加工站数量。
        const int available = ingredient_capacity(
            carbon ? actual : count(stock, input.first),
            actual,
            plan.reserve(input.first),
            input.second);
        const int units = std::min({ requested, capacity, available });
        if (units <= 1) {
            return units;
        }
        if (!set_batch(img, units) || !unchanged() || fraction(img, ingredient, input.second * units) != actual) {
            return std::nullopt;
        }
        return units;
    }

    enum class Result
    {
        Done,
        Unavailable,
        Failed
    };

    Result craft(const std::string& id, bool filler, int requested = 1)
    {
        const bool carbon = id == Carbon;
        const int rank = carbon ? 2 : plan.recipes.at(id).rarity;
        const int cost = 1 << (rank - 1);
        const int lmd = carbon ? 0 : rank * 100;
        const int money = count(stock, "4001") - legacy_lmd_floor;
        if ((!carbon && !plan.can_consume(stock, id)) || money < lmd) {
            return Result::Unavailable;
        }
        const int before = karma;
        if (!choose_recipe(id) || need_exit()) {
            report("RecipeError", id, current);
            return Result::Failed;
        }
        auto img = ctrler()->get_image();
        const auto name = current;
        if (!workshop(img) || !match_item(img, id, true) || !read_operator(img, name) ||
            (name == Deer && (before != karma || (!filler && (karma < KarmaTarget || rank != 3))))) {
            report("Guard", id, name);
            return Result::Failed;
        }
        const int mood_before = current_mood;
        int units = 1;
        if (filler) {
            if (lmd > 0) {
                requested = std::min(requested, money / lmd);
            }
            if (legacy_limit > 0) {
                requested = std::min(requested, legacy_limit - finished);
            }
            const auto batch = prepare_filler(img, id, cost, requested);
            if (!batch) {
                report("Guard", id, name);
                return Result::Failed;
            }
            units = *batch;
            if (units < 1) {
                return Result::Unavailable;
            }
        }
        const auto shown = read(img, { 1138, 208, 71, 37 }, true);
        const int expected = units * (cost + (name == "年" ? 2 : 0));
        LogInfo << "Restock expected mood cost" << expected << "shown" << shown << "units" << units;
        Matcher button(img);
        button.set_task_info("MiniGame@MaterialSynthesis@Start");
        const auto start = button.analyze();
        if (!start || current_mood < expected || (units == 1 && !one_unit(img)) ||
            ((name == Deer || name == "年") && shown != std::to_string(expected))) {
            report("Guard", id, name);
            return Result::Failed;
        }
        report("Craft", id, name, units);
        // 确认按钮只点击一次。网络超时或结算页不明时绝不重放。
        if (need_exit() || !ctrler()->click(Point(1100, 632)) || !sleep(2850)) {
            return Result::Failed;
        }
        ProcessTask obtain(*this, { "MiniGame@MaterialSynthesis@Obtain" });
        obtain.set_retry_times(8);
        if (!obtain.run() || need_exit()) {
            report("Uncertain", id, name, units);
            return Result::Failed;
        }
        finished += units;
        stock[id] += units;
        stock["4001"] -= lmd * units;
        if (!carbon) {
            byproducts.record(rank);
            for (const auto& [input, n] : plan.recipes.at(id).inputs) {
                stock[input] -= n * units;
            }
        }
        const auto after = ctrler()->get_image();
        if (!workshop(after) || !read_operator(after, name) || (name == Deer && current_mood >= mood_before) ||
            (filler && !valid_filler_result(before, mood_before, cost, units, karma, current_mood))) {
            report("Guard", id, name, units);
            return Result::Failed;
        }
        report("Done", id, name, units);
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
        int cursor = karma == KarmaTarget - 2 ? 1 : 0;
        auto available = fillers;
        while (can_continue()) {
            const auto purple = plan.next(stock, { 3 }, true);
            if (!purple || current_mood < 1) {
                break;
            }
            if (karma >= KarmaTarget) {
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

            const int remaining = legacy_limit > 0 ? legacy_limit - finished : MaxMood;
            const auto round = plan_fillers(karma, current_mood, available, cursor, remaining);
            if (std::ranges::all_of(round.batches, [](int units) { return units == 0; })) {
                break;
            }
            for (int i = 0; i < 3 && can_continue() && karma < KarmaTarget; ++i) {
                const int type = (cursor + i) % 3;
                if (round.batches[type] == 0) {
                    continue;
                }
                const auto choices =
                    type == 2 ? std::vector<std::string> { std::string(Carbon) } : plan.candidates(stock, type);
                available[type] = false;
                for (const auto& choice : choices) {
                    const auto result = craft(choice, true, round.batches[type]);
                    if (result == Result::Failed) {
                        return false;
                    }
                    if (result == Result::Done) {
                        available[type] = true;
                        // 白合绿后，之前不足的绿材料可能再次可用。
                        if (type == 0) {
                            available[1] = fillers[1];
                        }
                        report("DeerLog", {}, current);
                        break;
                    }
                }
            }
            cursor = round.next;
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
