#include "InfrastProcessingTask.h"

#include <algorithm>

#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "Task/ProcessTask.h"
#include "Utils/Logger.hpp"
#include "Vision/Infrast/InfrastOperImageAnalyzer.h"
#include "Vision/RegionOCRer.h"

bool asst::InfrastProcessingTask::open_workshop()
{
    // 禁用收获入口。实际换班、宿舍调度以及常规基建的任务数据均不参与。
    ProcessTask base(*this, { "InfrastBegin" });
    if (!base.override_next("InfrastEnteredFlag", { "Stop" }) ||
        !base.override_next("InfrastNotification", { "InfrastExitReward" }) || !base.run() || need_exit()) {
        return false;
    }
    swipe_to_the_right_of_main_ui();
    if (!enter_facility(0, false)) {
        swipe_to_the_left_of_main_ui();
        if (!enter_facility(0, false)) {
            swipe_to_right_of_main_ui();
            if (!enter_facility()) {
                return false;
            }
        }
    }
    return !need_exit() && ctrler()->click(Point(85, 610)) && sleep(900) &&
           ProcessTask(*this, { "MiniGame@MaterialSynthesis@Workshop" }).run();
}

std::optional<std::string>
    asst::InfrastProcessingTask::select_restock_operator(const std::vector<std::string>& names, int min_mood)
{
    if (names.empty() || need_exit() || !ProcessTask(*this, { "MiniGame@MaterialSynthesis@OpenOperatorList" }).run()) {
        return std::nullopt;
    }
    close_quick_formation_expand_role();
    detect_current_facility_number();
    const auto replace = Task.get<OcrTaskInfo>("CharsNameOcrReplace");
    // 只有首选可以提前结束搜索。其余候选先记录，再按队列顺序定位和复核头像。
    size_t best = names.size();
    std::optional<infrast::Oper> candidate;
    for (int page = 0; page < 32 && !need_exit(); ++page) {
        InfrastOperImageAnalyzer analyzer(ctrler()->get_image());
        analyzer.set_to_be_calced(InfrastOperImageAnalyzer::ToBeCalced::All);
        analyzer.set_facility(facility_name());
        if (!analyzer.analyze()) {
            return std::nullopt;
        }
        for (const auto& oper : analyzer.get_result()) {
            if (oper.face_hash.empty() || oper.mood_ratio * 24 + 0.5 < min_mood) {
                continue;
            }
            RegionOCRer reader(oper.name_img);
            reader.set_replace(replace->replace_map, replace->replace_full);
            reader.set_bin_expansion(0);
            const auto text = reader.analyze();
            if (!text) {
                continue;
            }
            const auto it = std::ranges::find(names, text->text);
            const size_t index = static_cast<size_t>(it - names.begin());
            const int needed = min_mood + (text->text == "年" ? 2 : 0);
            if (index >= best || oper.mood_ratio * 24 + 0.5 < needed ||
                (!oper.selected && stationed_in_production_facility(oper))) {
                continue;
            }
            best = index;
            candidate = oper;
            if (best == 0) {
                break;
            }
        }
        if (best == 0 || analyzer.get_num_of_opers_with_skills() == 0) {
            break;
        }
        swipe_of_operlist();
    }
    if (!candidate) {
        if (!need_exit()) {
            ProcessTask(*this, { "MiniGame@MaterialSynthesis@ReturnFromOperatorList" }).run();
        }
        return std::nullopt;
    }
    // 复用单槽位选中复核。只有确认后的姓名也匹配时，调用方才允许加工。
    if (best != 0) {
        swipe_to_the_left_of_operlist();
    }
    bool changed = false;
    if (need_exit() || !locate_and_select_material_synthesis_operator(*candidate, changed, (min_mood - 0.5) / 24.0) ||
        !confirm_material_synthesis_selection()) {
        return std::nullopt;
    }
    LogInfo << __FUNCTION__ << "selected" << names[best];
    return names[best];
}
