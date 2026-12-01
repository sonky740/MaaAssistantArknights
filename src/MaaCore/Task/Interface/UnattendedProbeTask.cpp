#include "UnattendedProbeTask.h"

#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"

bool asst::UnattendedProbeTask::set_params(const json::value& params)
{
    const auto probe = params.get("probe", std::string());
    if (params.get("client_type", std::string()) != "YoStarKR" || !Task.is_explicit_task("UnattendedProtectedScreen")) {
        return false;
    }
    if (probe == "Title") {
        m_candidates = { "UnattendedTitle",
                         "UnattendedGameStart",
                         "UnattendedNotice",
                         "UnattendedDailyAttendance",
                         "UnattendedHuntingAttendance" };
    }
    else if (probe == "Battle") {
        m_candidates = { "BattleOfficiallyBegin" };
    }
    else if (probe == "Mizuki" || probe == "RA4") {
        const auto entry = Task.get("Unattended" + probe + "Entry");
        if (!entry) {
            return false;
        }
        m_candidates = entry->next;
    }
    else {
        return false;
    }
    return !m_candidates.empty() && std::ranges::all_of(m_candidates, [](const auto& name) {
        auto task = Task.get(name);
        return task && (task->algorithm == AlgorithmType::MatchTemplate || task->algorithm == AlgorithmType::OcrDetect);
    });
}

bool asst::UnattendedProbeTask::run()
{
    if (need_exit()) {
        return false;
    }
    const auto frame = ctrler()->get_image_if_available();
    if (frame.empty()) {
        return false;
    }
    PipelineAnalyzer probe(frame, {}, m_inst);
    probe.set_tasks({ "RoguelikeAuthenticationFailed", "UnattendedProtectedScreen" });
    if (probe.analyze()) {
        callback(AsstMsg::SubTaskExtraInfo, basic_info_with_what("UnattendedBlocked"));
        return false;
    }
    probe.set_tasks(m_candidates);
    const auto result = probe.analyze();
    if (!result) {
        return false;
    }
    if (result->task_ptr->name == "UnattendedMizukiThemeCard") {
        probe.set_tasks({ "UnattendedMizukiThemePan" });
        if (!probe.analyze()) {
            return false;
        }
    }
    if (result->task_ptr->name == "UnattendedMizukiThemePan" || result->task_ptr->name == "UnattendedMizukiThemeCard") {
        probe.set_tasks({ "UnattendedThemeEnterButton" });
        if (!probe.analyze()) {
            return false;
        }
    }
    if (result->task_ptr->name == "UnattendedMizukiBattleDetail") {
        for (const auto* name : { "UnattendedMizukiBattleReadyButton", "UnattendedMizukiMapFloor" }) {
            probe.set_tasks({ name });
            if (!probe.analyze()) {
                return false;
            }
        }
    }
    if (result->task_ptr->name == "UnattendedRA4Open") {
        probe.set_tasks({ "UnattendedOtherStageHeader" });
        if (probe.analyze()) {
            return false;
        }
        probe.set_tasks({ "UnattendedRA4Header" });
        if (!probe.analyze()) {
            return false;
        }
    }
    auto info = basic_info_with_what("UnattendedScreen");
    info["details"]["screen"] = result->task_ptr->name;
    callback(AsstMsg::SubTaskExtraInfo, info);
    return true;
}
