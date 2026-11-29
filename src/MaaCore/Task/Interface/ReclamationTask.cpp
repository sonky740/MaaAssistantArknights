#include "ReclamationTask.h"

#include <climits>

#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "Task/ProcessTask.h"

// 通用配置及插件
#include "Task/Reclamation/ReclamationConfig.h"

// TalesMode::ProsperityInSave 专用配置及插件
#include "Task/Reclamation/ReclamationCraftTaskPlugin.h"

#include "Utils/Logger.hpp"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"

asst::ReclamationTask::ReclamationTask(const AsstCallback& callback, Assistant* inst) :
    InterfaceTask(callback, inst, TaskType),
    m_reclamation_task_ptr(
        std::make_shared<ProcessTask>(
            [this, callback](AsstMsg msg, const json::value& detail, Assistant* assistant) {
                if (m_ra4 && m_settlement_stop.halt_between_rounds()) {
                    m_reclamation_task_ptr->set_enable(false);
                }
                if (callback) {
                    callback(msg, detail, assistant);
                }
            },
            inst,
            TaskType)),
    m_config_ptr(std::make_shared<ReclamationConfig>())
{
    LogTraceFunction;

    // TalesMode::ProsperityInSave 专用参数
    m_reclamation_task_ptr->register_plugin<ReclamationCraftTaskPlugin>(m_config_ptr);

    m_reclamation_task_ptr->set_click_handler([this](std::string_view task, const Rect& rect) {
        if (m_ra4) {
            return m_settlement_stop.click(task, [&] { return ctrler()->click(rect); });
        }
        if (task == "Tales@RA@PNS-RecoveredBelowLimit" || task == "Tales@RA@PNS-RecoveredReachLimit") {
            const auto& hit = m_reclamation_task_ptr->get_last_hit();
            if (!hit || !hit->image || hit->image->empty()) {
                return false;
            }
            PipelineAnalyzer title(*hit->image, Rect(), m_inst);
            title.set_tasks({ "Tales@RA@PNS-RecoverSettlement" });
            if (!title.analyze()) {
                LogWarn << "Stopping Tales recovery: missing settlement title";
                return false;
            }
            return ctrler()->click(rect);
        }
        ctrler()->click(rect);
        return true;
    });

    m_subtasks.emplace_back(m_reclamation_task_ptr);
}

bool asst::ReclamationTask::run()
{
    if (m_ra4) {
        callback(AsstMsg::SubTaskExtraInfo, basic_info_with_what("RA4SettlementAvailable"));
    }
    const bool success = InterfaceTask::run();
    if (m_settlement_stop.requested() && m_settlement_stop.finish_sent()) {
        m_settlement_confirmed = confirm_settlement();
    }
    return success;
}

bool asst::ReclamationTask::confirm_settlement()
{
    // A delivered Finish click can leave the result panel visible.
    for (int attempt = 0; attempt < 10 && !need_exit(); ++attempt) {
        if (attempt && !sleep(500)) {
            return false;
        }
        const auto frame = ctrler()->get_image_if_available();
        if (frame.empty()) {
            return false;
        }
        PipelineAnalyzer analyzer(frame, Rect(), m_inst);
        const auto matches = [&](std::vector<std::string> tasks) {
            analyzer.set_tasks(std::move(tasks));
            return analyzer.analyze().has_value();
        };
        if (matches(
                { "RelaunchAnchor@RA@RA4-FinishConstruction",
                  "RelaunchAnchor@RA@RA4-ContinueAfterSettlement",
                  "UnattendedOtherStageHeader",
                  "UnattendedProtectedScreen" })) {
            continue;
        }
        if ((matches({ "UnattendedRA4Header" }) && matches({ "UnattendedRA4Open" })) ||
            (matches({ "UnattendedRA4MapPan" }) && matches({ "UnattendedRA4MapCard" }))) {
            return true;
        }
    }
    return false;
}

bool asst::ReclamationTask::request_settlement_stop()
{
    if (!m_ra4) {
        return false;
    }
    m_settlement_stop.request();
    return true;
}

bool asst::ReclamationTask::set_params(const json::value& params)
{
    LogTraceFunction;

    if (!m_config_ptr->verify_and_load_params(params)) {
        return false;
    }

    const std::string& theme = m_config_ptr->get_theme();
    const auto& mode = m_config_ptr->get_mode();

    const auto* stage = std::get_if<RelaunchAnchorMode>(&mode);
    m_ra4 = stage && *stage == RelaunchAnchorMode::RA4 && theme == ReclamationTheme::RelaunchAnchor &&
            params.get("client_type", std::string()) == "YoStarKR" && Task.is_explicit_task("UnattendedRA4Header");
    if (unattended) {
        if (!m_ra4) {
            return false;
        }
        m_reclamation_task_ptr->set_tasks({ "UnattendedRA4Entry" });
        m_reclamation_task_ptr->override_next(
            "RelaunchAnchor@RA@RA4-FinishConstruction",
            { "UnattendedRA4Open",
              "UnattendedRA4Prepare",
              "UnattendedRA4MapCard",
              "RelaunchAnchor@RA@RA4-FinishConstruction" });
        return true;
    }

    if (theme == ReclamationTheme::Fire) {
        Log.info(__FUNCTION__, "Reclamation Algorithm theme", theme, "is no longer available");
        m_reclamation_task_ptr->set_tasks({ "Stop" });
        return true;
    }

    m_reclamation_task_ptr->set_times_limit("RA@Store@EnterStore", INT_MAX);

    if (const auto* ra_mode = std::get_if<RelaunchAnchorMode>(&mode)) {
        // 重启锚点：根据 mode 选择关卡入口
        const int stage = static_cast<int>(*ra_mode);
        std::string stage_str;
        switch (stage) {
        case static_cast<int>(RelaunchAnchorMode::RA1):
            stage_str = "1";
            break;
        case static_cast<int>(RelaunchAnchorMode::RA4):
            stage_str = "4";
            break;
        case static_cast<int>(RelaunchAnchorMode::RA15):
            stage_str = "15";
            break;
        default:
            stage_str = "1";
            break;
        }
        const std::string task_name = theme + "@RA@RA" + stage_str + "-Entry";
        m_reclamation_task_ptr->set_tasks({ task_name });
        m_reclamation_task_ptr->set_times_limit("RA@Store@EnterStore", 0);
    }
    else if (const auto* tales_mode = std::get_if<TalesMode>(&mode)) {
        switch (*tales_mode) {
        case TalesMode::ProsperityNoSave:
            m_reclamation_task_ptr->set_tasks({ theme + "@RA@ProsperityNoSave" });
            if (!params.get("clear_store", false)) {
                m_reclamation_task_ptr->set_times_limit("RA@Store@EnterStore", 0);
            }
            break;
        case TalesMode::ProsperityInSave:
            m_reclamation_task_ptr->set_tasks({ theme + "@RA@ProsperityInSave" });
            break;
        default:
            break;
        }
    }

    // 各生息演算插件根据 params 设置插件专用参数, 停用不应被启用的插件
    for (const TaskPluginPtr& plugin : m_reclamation_task_ptr->get_plugins()) {
        if (const auto& reclamation_task_plugin = std::dynamic_pointer_cast<AbstractReclamationTaskPlugin>(plugin);
            reclamation_task_plugin != nullptr) {
            reclamation_task_plugin->set_enable(reclamation_task_plugin->load_params(params));
        }
    }

    return true;
}
