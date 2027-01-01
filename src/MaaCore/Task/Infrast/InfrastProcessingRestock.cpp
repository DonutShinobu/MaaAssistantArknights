#include "InfrastProcessingTask.h"

#include <algorithm>
#include <chrono>

#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "Task/ProcessTask.h"
#include "Task/Workshop/WorkshopEntrance.h"
#include "Utils/Logger.hpp"
#include "Vision/Infrast/InfrastFacilityImageAnalyzer.h"
#include "Vision/Infrast/InfrastOperImageAnalyzer.h"
#include "Vision/Matcher.h"
#include "Vision/OCRer.h"
#include "Vision/RegionOCRer.h"

bool asst::InfrastProcessingTask::enter_restock_facility(bool retry)
{
    using Clock = std::chrono::steady_clock;
    using Entrance = workshop::WorkshopEntrance<Rect>;
    const auto started_at = Clock::now();
    auto deadline = started_at + std::chrono::seconds(12);
    const auto facility = facility_name();
    Entrance entrance(retry);
    bool waiting_for_credit = false;

    auto locate = [&](const cv::Mat& img, bool& mini) -> std::optional<Rect> {
        if (img.empty()) {
            return std::nullopt;
        }
        Matcher overview(img);
        overview.set_task_info("InfrastEnteredFlag");
        if (!overview.analyze()) {
            return std::nullopt;
        }
        // 线索结算提示可能晚于总览出现，也可能连续弹出。不要点击通知或降低设施的匹配阈值。
        OCRer credit(img, { 1030, 55, 250, 300 });
        credit.set_required({ "信用点", "搜集线索" });
        if (credit.analyze()) {
            if (!waiting_for_credit) {
                LogInfo << __FUNCTION__ << "waiting for credit notification";
                waiting_for_credit = true;
            }
            return std::nullopt;
        }
        waiting_for_credit = false;
        InfrastFacilityImageAnalyzer analyzer(img);
        analyzer.set_to_be_analyzed({ facility });
        if (!analyzer.analyze()) {
            return Rect {};
        }
        mini = analyzer.get_view_type() == InfrastFacilityImageAnalyzer::ViewType::Mini;
        return analyzer.get_rect(facility, 0);
    };

    while (!need_exit() && Clock::now() < deadline) {
        const auto img = ctrler()->get_image();
        const auto captured_at = Clock::now();
        bool mini = false;
        const auto rect = locate(img, mini);
        if (rect && !rect->empty()) {
            // 初次定位后仍可能缩放或弹出通知，给再次确认留出时间。上限从进入总览时计算。
            deadline = started_at + std::chrono::seconds(18);
        }
        if (need_exit() || Clock::now() >= deadline) {
            break;
        }
        switch (entrance.observe(rect, mini, captured_at)) {
        case Entrance::Action::Wait:
            if (!sleep(250)) {
                return false;
            }
            break;
        case Entrance::Action::Enter:
            // 信用点 OCR 耗时较长，期间可能已放大。点击小图前用最新帧快速复核原位置。
            if (mini) {
                const auto latest = ctrler()->get_image();
                if (latest.empty()) {
                    break;
                }
                Matcher confirm(latest);
                confirm.set_task_info("InfrastProcessingMini");
                confirm.set_roi(*rect);
                if (!confirm.analyze()) {
                    LogInfo << __FUNCTION__ << "workshop moved before tap";
                    break;
                }
                if (need_exit() || Clock::now() >= deadline) {
                    return false;
                }
            }
            LogInfo << __FUNCTION__ << "stable workshop" << *rect << "retry" << retry << "mini" << mini;
            click_facility(0, rect->center_zoom(0.25));
            return !need_exit();
        case Entrance::Action::SwipeRight:
            swipe_to_the_right_of_main_ui();
            break;
        case Entrance::Action::SwipeLeft:
            swipe_to_the_left_of_main_ui();
            break;
        case Entrance::Action::NudgeRight:
            swipe_to_right_of_main_ui();
            break;
        case Entrance::Action::NotFound:
            LogWarn << __FUNCTION__ << "workshop not found";
            save_img(utils::path("debug") / utils::path("infrast") / utils::path("enter_facility"), false);
            return false;
        }
    }
    if (!need_exit()) {
        LogWarn << __FUNCTION__ << "workshop navigation timed out" << "credit" << waiting_for_credit << "retry"
                << retry;
    }
    return false;
}

bool asst::InfrastProcessingTask::open_workshop()
{
    // 补库仅借用基建导航。铃铛可能先于总览匹配，必须在点击前截停，避免打开待办面板。
    ProcessTask base(*this, { "InfrastBegin" });
    base.set_times_limit("InfrastNotification", 0).set_times_limit("InfrastEnteredFlag", 0).set_retry_times(12);
    if (!base.run() || !enter_restock_facility(false)) {
        return false;
    }

    // 总览仍在时只允许重新定位一次。进驻信息只用于确认已进入房间，不打开干员列表。
    ProcessTask room(*this, { "InfrastStationedInfo", "InfrastEnteredFlag" });
    room.set_times_limit("InfrastStationedInfo", 0).set_times_limit("InfrastEnteredFlag", 0).set_retry_times(8);
    if (!room.run() || need_exit()) {
        return false;
    }
    if (room.get_last_task_name() == "InfrastEnteredFlag") {
        if (!enter_restock_facility(true) || !room.run()) {
            return false;
        }
    }
    return room.get_last_task_name() == "InfrastStationedInfo" && !need_exit() && ctrler()->click(Point(85, 610)) &&
           sleep(900) && ProcessTask(*this, { "MiniGame@MaterialSynthesis@Workshop" }).set_retry_times(8).run();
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
    constexpr int ReviewRetries = 3;
    bool changed = false;
    if (need_exit() ||
        !locate_and_select_material_synthesis_operator(*candidate, changed, (min_mood - 0.5) / 24.0, ReviewRetries) ||
        !confirm_material_synthesis_selection()) {
        return std::nullopt;
    }
    LogInfo << __FUNCTION__ << "selected" << names[best];
    return names[best];
}
