#include "Assistant.h"
#include "AsstCaller.h"
#include "Config/TaskData.h"
#include "Config/TemplResource.h"
#include "Controller/Controller.h"
#include "Task/Interface/ReclamationTask.h"
#include "Task/Interface/RoguelikeTask.h"
#include "Task/Interface/UnattendedProbeTask.h"
#include "Task/ProcessTask.h"
#include "Task/Roguelike/RoguelikeInvestTaskPlugin.h"

#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <optional>

namespace
{
struct UnexpectedInput
{
};

class ReplayDevice final : public asst::ControllerAPI
{
public:
    cv::Mat frame;
    std::function<void()> before_capture;
    int captures = 0;
    bool allow_swipe = false;
    int swipes = 0;
    std::optional<asst::Rect> expected_click;
    int clicks = 0;

    bool screencap(cv::Mat& image, bool) override
    {
        ++captures;
        if (before_capture) {
            before_capture();
        }
        image = frame.clone();
        return !image.empty();
    }

    bool click(const asst::Point& point) override
    {
        if (!expected_click || !expected_click->include(point)) {
            throw UnexpectedInput {};
        }
        ++clicks;
        return true;
    }

    bool connect(const std::string&, const std::string&, const std::string&) override { return false; }

    bool inited() const noexcept override { return true; }

    const std::string& get_uuid() const override { return m_uuid; }

    size_t get_pipe_data_size() const noexcept override { return 0; }

    size_t get_version() const noexcept override { return 0; }

    bool start_game(const std::string&) override { return false; }

    bool stop_game(const std::string&) override { return false; }

    bool input(const std::string&) override { throw UnexpectedInput {}; }

    bool swipe(const asst::Point&, const asst::Point&, int, asst::SwipeExtraDirection, double, double, bool) override
    {
        if (!allow_swipe) {
            throw UnexpectedInput {};
        }
        ++swipes;
        return true;
    }

    bool inject_input_event(const asst::InputEvent&) override { throw UnexpectedInput {}; }

    bool press_esc() override { throw UnexpectedInput {}; }

    asst::ControlFeat::Feat support_features() const noexcept override { return {}; }

    std::pair<int, int> get_screen_res() const noexcept override { return { 1280, 720 }; }

private:
    const std::string m_uuid = "offline";
};

cv::Mat read_frame(const char* path)
{
    auto frame = cv::imread(path);
    if (frame.empty() || frame.cols * 9 != frame.rows * 16) {
        return {};
    }
    cv::resize(frame, frame, { 1280, 720 }, 0, 0, cv::INTER_AREA);
    return frame;
}

#include "invest_transition_replay.h"

bool mizuki_catalog(asst::Assistant& assistant, ReplayDevice& device, std::string_view expected)
{
    asst::RoguelikeTask roguelike(nullptr, &assistant);
    roguelike.unattended = true;
    if (!roguelike.set_params(
            json::object { { "theme", "Mizuki" },
                           { "mode", 0 },
                           { "client_type", "YoStarKR" },
                           { "unattended", true } })) {
        return false;
    }
    auto& task = *roguelike.m_roguelike_task_ptr;
    const auto route = task.m_next_override.find("Mizuki@Roguelike@IntegratedStrategies");
    if (route == task.m_next_override.end() || route->second.front() != "UnattendedMizukiOverview") {
        return false;
    }
    device.expected_click.reset();
    if (expected == "select") {
        device.expected_click = asst::Rect(420, 445, 336, 177);
    }
    else if (expected == "enter") {
        device.expected_click = asst::Rect(623, 621, 142, 43);
    }
    if (expected == "exhausted") {
        const int clicks = device.clicks;
        const int swipes = device.swipes;
        task.set_tasks(asst::Task.get("UnattendedMizukiOverview")->next)
            .set_times_limit("UnattendedMizukiThemePan", 0)
            .set_times_limit("UnattendedMizukiThemeCard", 0)
            .set_task_delay(0);
        task.set_retry_times(0);
        assistant.ctrler()->set_unattended_task(20);
        const bool failed = !task.run();
        assistant.ctrler()->set_unattended_task(0);
        return failed && device.clicks == clicks && device.swipes == swipes;
    }
    const bool should_click = device.expected_click.has_value();
    device.allow_swipe = expected == "pan";
    const int clicks = device.clicks;
    const int swipes = device.swipes;
    auto controller = assistant.ctrler();
    controller->set_unattended_task(20);
    task.set_retry_times(0);
    asst::ProcessTask::ActionGuard guard;
    const auto [status, hit] = task.find_and_run_task(asst::Task.get(route->second.front())->next, guard);
    const bool ok = expected == "unknown" ? !hit || status == asst::ProcessTask::NodeStatus::TerminalScreen
                    : expected == "blocked"
                        ? controller->unattended_blocked()
                        : status == asst::ProcessTask::NodeStatus::Success && hit && !controller->unattended_blocked();
    const bool inputs = device.clicks == clicks + should_click && device.swipes == swipes + device.allow_swipe;
    device.allow_swipe = false;
    device.expected_click.reset();
    controller->set_unattended_task(0);
    return ok && inputs;
}

bool mizuki_battle_detail(asst::Assistant& assistant, ReplayDevice& device, bool cold, std::string_view expected)
{
    asst::RoguelikeTask roguelike(nullptr, &assistant);
    roguelike.unattended = true;
    if (!roguelike.set_params(
            json::object { { "theme", "Mizuki" },
                           { "mode", 0 },
                           { "client_type", "YoStarKR" },
                           { "unattended", true } })) {
        return false;
    }
    auto& task = *roguelike.m_roguelike_task_ptr;
    const std::string previous = cold ? "UnattendedMizukiEntry" : "Mizuki@Roguelike@ReturnToMap";
    const auto route = task.m_next_override.find(previous);
    const auto& candidates = route == task.m_next_override.end() ? asst::Task.get(previous)->next : route->second;
    task.set_retry_times(0);
    const int clicks = device.clicks;
    const bool map_node = cold && expected == "map";
    const bool offshore_island = expected == "matched-offshore-island";
    const bool allowed = expected == "matched" || offshore_island;
    if (map_node) {
        device.expected_click = asst::Rect(329, 301, 126, 44);
    }
    else if (allowed) {
        device.expected_click = asst::Rect(1062, offshore_island ? 467 : 487, 156, 86);
    }
    auto controller = assistant.ctrler();
    controller->set_unattended_task(21);
    controller->set_unattended_anchor(previous);
    asst::ProcessTask::ActionGuard guard;
    const auto [status, hit] = task.find_and_run_task(candidates, guard);
    const bool ok =
        allowed ? hit && status == asst::ProcessTask::NodeStatus::Success &&
                      hit->name == (cold ? "UnattendedMizukiBattleDetail" : "UnattendedMizukiBattleReenter") &&
                      hit->next == std::vector<std::string> { cold ? "Mizuki@Roguelike@QuickFormation"
                                                                   : "Mizuki@Roguelike@StartAction" }
        : map_node
            ? hit && hit->name == "Mizuki@Roguelike@StageCombatOps" && status == asst::ProcessTask::NodeStatus::Success
            : !hit || controller->unattended_blocked() || status == asst::ProcessTask::NodeStatus::TerminalScreen;
    device.expected_click.reset();
    controller->set_unattended_task(0);
    return ok && device.clicks == clicks + (allowed || map_node);
}

bool mizuki_transition(
    asst::Assistant& assistant,
    ReplayDevice& device,
    const std::string& previous,
    std::string_view expected,
    const cv::Mat& next_frame = {})
{
    asst::RoguelikeTask roguelike(nullptr, &assistant);
    roguelike.unattended = true;
    if (!roguelike.set_params(
            json::object { { "theme", "Mizuki" },
                           { "mode", 0 },
                           { "client_type", "YoStarKR" },
                           { "unattended", true } })) {
        return false;
    }
    auto& task = *roguelike.m_roguelike_task_ptr;
    const auto route = task.m_next_override.find(previous);
    const auto& candidates = route == task.m_next_override.end() ? asst::Task.get(previous)->next : route->second;
    auto controller = assistant.ctrler();
    controller->set_unattended_task(23);
    controller->set_unattended_anchor(previous);
    const int clicks = device.clicks;
    if (expected == "reveal") {
        device.expected_click = asst::Rect(1180, 15, 85, 60);
    }
    else if (expected == "map") {
        device.expected_click = asst::Rect(781, 300, 127, 47);
    }
    else if (expected == "reward-completed") {
        device.expected_click = asst::Rect(630, 630, 1, 1);
    }
    task.set_retry_times(next_frame.empty() ? 0 : 1);
    task.set_task_delay(0);
    if (!next_frame.empty()) {
        const int captures = device.captures;
        device.before_capture = [&, captures] {
            if (device.captures > captures + 1) {
                device.frame = next_frame;
            }
        };
    }
    asst::ProcessTask::ActionGuard guard;
    auto [status, hit] = task.find_and_run_task(candidates, guard);
    if (hit && hit->algorithm == asst::AlgorithmType::JustReturn && hit->action == asst::ProcessTaskAction::DoNothing &&
        status == asst::ProcessTask::NodeStatus::Success) {
        std::tie(status, hit) = task.find_and_run_task(hit->next, guard);
    }
    bool ok = false;
    if (expected == "unknown") {
        ok = !hit && status == asst::ProcessTask::NodeStatus::RetryFailed;
    }
    else if (expected == "blocked") {
        ok = controller->unattended_blocked() || status == asst::ProcessTask::NodeStatus::TerminalScreen;
    }
    else if (expected == "choose" && hit && hit->name == "UnattendedMizukiEncounterOptionsReady") {
        const auto original = device.frame.clone();
        const auto& confirm =
            asst::TemplResource::get_instance().get_templ("Mizuki@Roguelike@StageEncounterLeaveConfirm.png");
        int observations = 0;
        device.before_capture = [&] {
            device.frame = original.clone();
            if (device.clicks == clicks) {
                device.expected_click = asst::Rect(1175, 255, 100, 60);
            }
            else if (device.clicks == clicks + 1) {
                const int y = ++observations == 1 ? 270 : 450;
                confirm.copyTo(device.frame(cv::Rect(1100, y, confirm.cols, confirm.rows)));
                device.expected_click = asst::Rect(1100, 450, confirm.cols, confirm.rows);
            }
            else {
                device.frame = cv::Mat::zeros(original.size(), original.type());
                device.expected_click.reset();
            }
        };
        std::tie(status, hit) = task.find_and_run_task(hit->next, guard);
        device.before_capture = {};
        controller->set_unattended_task(0);
        return hit && status == asst::ProcessTask::NodeStatus::Success && device.clicks == clicks + 2;
    }
    else if (hit && status == asst::ProcessTask::NodeStatus::Success) {
        ok = expected == "reveal"             ? hit->name.ends_with("UnattendedMizukiRecruitReveal")
             : expected == "map"              ? hit->name == "Mizuki@Roguelike@StageEncounter"
             : expected == "reward-completed" ? hit->name == "Mizuki@Roguelike@GetDropCompleted"
             : expected == "rewards"          ? hit->name == "UnattendedMizukiRewards"
                                              : hit->name == "UnattendedMizukiEncounterOptionsReady";
    }
    const bool correct_clicks = device.clicks == clicks + device.expected_click.has_value();
    device.expected_click.reset();
    device.before_capture = {};
    controller->set_unattended_task(0);
    return ok && correct_clicks;
}

bool mizuki_start_recruit(
    asst::Assistant& assistant,
    ReplayDevice& device,
    const cv::Mat& vouchers,
    const cv::Mat& operators)
{
    asst::RoguelikeTask roguelike(nullptr, &assistant);
    roguelike.unattended = true;
    if (vouchers.empty() || operators.empty() ||
        !roguelike.set_params(
            json::object { { "theme", "Mizuki" },
                           { "mode", 0 },
                           { "core_char", "维什戴尔" },
                           { "client_type", "YoStarKR" },
                           { "unattended", true } })) {
        return false;
    }
    auto& task = *roguelike.m_roguelike_task_ptr;
    const int before = device.clicks;
    device.before_capture = [&] {
        device.frame = device.clicks == before ? vouchers : operators;
    };
    device.expected_click = asst::Rect(805, 320, 240, 120);
    assistant.ctrler()->set_unattended_task(21);
    task.set_retry_times(0);
    asst::ProcessTask::ActionGuard guard;
    const auto [status, hit] = task.find_and_run_task({ "Mizuki@Roguelike@RecruitMain" }, guard);
    const bool ok = status == asst::ProcessTask::NodeStatus::Success && hit &&
                    !assistant.ctrler()->unattended_blocked() && device.clicks == before + 1;
    device.before_capture = {};
    device.expected_click.reset();
    assistant.ctrler()->set_unattended_task(0);
    return ok;
}

bool mizuki_victory_sequence(
    asst::Assistant& assistant,
    ReplayDevice& device,
    const cv::Mat& victory,
    const cv::Mat& changed,
    bool rewards)
{
    if (victory.empty() || changed.empty()) {
        return false;
    }
    const std::string result = "Mizuki@Roguelike@MissionCompletedFlag";
    const std::string advance = "Mizuki@Roguelike@ClickToDrops";
    const auto target = asst::Task.get(advance)->specific_rect;
    auto controller = assistant.ctrler();
    asst::RoguelikeTask roguelike(nullptr, &assistant);
    roguelike.unattended = true;
    if (!roguelike.set_params(
            json::object { { "theme", "Mizuki" },
                           { "mode", 0 },
                           { "client_type", "YoStarKR" },
                           { "unattended", true } })) {
        return false;
    }
    auto& task = *roguelike.m_roguelike_task_ptr;
    task.set_retry_times(0);
    asst::ProcessTask::ActionGuard guard;
    auto step = [&](const std::string& from, const std::string& expected) {
        const auto override = task.m_next_override.find(from);
        const auto& next = override == task.m_next_override.end() ? asst::Task.get(from)->next : override->second;
        const auto [status, hit] = task.find_and_run_task(next, guard);
        return status == asst::ProcessTask::NodeStatus::Success && hit && hit->name == expected;
    };
    auto start = [&] {
        device.frame = victory;
        device.expected_click = target;
        controller->set_unattended_task(24);
        controller->mark_unattended_battle_ended();
        controller->set_unattended_anchor("Mizuki@Roguelike@StartAction@LoadingText");
        controller->set_unattended_anchor("Mizuki@Roguelike@StartAction@LoadingIcon");
        controller->set_unattended_anchor(result);
    };
    const auto before = device.clicks;
    start();
    bool ok = step(result, advance);
    if (rewards) {
        if (!ok || !step(advance, advance)) {
            std::cout << "ROUTE ClickToDrops failed, clicks=" << device.clicks - before << std::endl;
            device.expected_click.reset();
            controller->set_unattended_task(0);
            return false;
        }
        device.frame = changed;
        device.expected_click.reset();
        ok &= step(advance, "UnattendedMizukiRewards") && device.clicks == before + 2;
        start();
        ok &= controller->click(target) && controller->click(target);
        device.expected_click.reset();
        ok &= !controller->click(target) && controller->unattended_blocked();
        start();
        ok &= step(result, advance);
        device.frame = changed;
        device.expected_click.reset();
        ok &= step(advance, "UnattendedMizukiRewards");
        device.frame = victory;
        controller->set_unattended_anchor(result);
        ok &= !controller->click(target) && controller->unattended_blocked();
        start();
        ok &= controller->click(target);
        controller->set_unattended_anchor("Mizuki@Roguelike@StartAction@LoadingText");
        controller->set_unattended_anchor(result);
        device.expected_click.reset();
        ok &= !controller->click(target) && controller->unattended_blocked();
        start();
        controller->set_unattended_task(25);
        controller->set_unattended_anchor(result);
        device.expected_click.reset();
        ok &= !controller->click(target) && controller->unattended_blocked();
        start();
        controller->set_unattended_battle(true);
        controller->set_unattended_battle(false);
        device.expected_click.reset();
        ok &= !controller->click(target) && controller->unattended_blocked();
        start();
        device.expected_click = asst::Rect(500, 500, 1, 1);
        ok &= !controller->click(*device.expected_click) && controller->unattended_blocked();
        controller->set_unattended_task(0);
        ok &= controller->click(*device.expected_click);
        roguelike.unattended = false;
        ok &= roguelike.set_params(json::object { { "theme", "Mizuki" }, { "mode", 0 }, { "client_type", "YoStarKR" } }) &&
              !task.m_next_override.contains(result) && !task.m_next_override.contains(advance);
    }
    else {
        device.frame = changed;
        device.expected_click.reset();
        ok &= !controller->click(target) && controller->unattended_blocked() && device.clicks == before + 1;
    }
    device.expected_click.reset();
    controller->set_unattended_task(0);
    return ok;
}

bool synthetic_route(asst::Assistant& assistant, ReplayDevice& device, const char* atlas_path)
{
    const auto atlas = cv::imread(atlas_path);
    if (atlas.size() != cv::Size(300, 384)) {
        return false;
    }
    auto controller = assistant.ctrler();
    asst::ProcessTask task(nullptr, &assistant, "unattended-synthetic");
    asst::ProcessTask::ActionGuard guard;
    task.set_retry_times(0);
    device.frame = cv::Mat(720, 1280, CV_8UC3, cv::Scalar::all(28));
    auto blank = [&] {
        device.frame.setTo(cv::Scalar::all(28));
    };
    auto label = [&](int row, int x, int y, int width) {
        atlas(cv::Rect(0, row * 48, width, 48)).copyTo(device.frame(cv::Rect(x, y, width, 48)));
    };
    auto button = [&](std::string name, int x, int y) {
        const auto& image = asst::TemplResource::get_instance().get_templ(name);
        image.copyTo(device.frame(cv::Rect(cv::Point(x, y), image.size())));
    };
    auto step = [&](const char* from, const char* expected, std::optional<asst::Rect> target) {
        device.expected_click = target;
        const auto before = device.clicks;
        const auto [status, hit] = task.find_and_run_task(asst::Task.get(from)->next, guard);
        std::cout << "ROUTE " << from << " => " << (hit ? hit->name : "unknown") << std::endl;
        return status == asst::ProcessTask::NodeStatus::Success && hit && hit->name == expected &&
               !controller->unattended_blocked() && device.clicks == before + target.has_value();
    };
    controller->set_unattended_task(11);
    button("CloseAnno.png", 1185, 50);
    controller->set_unattended_anchor("UnattendedPopupClose");
    if (controller->click(asst::Rect(1185, 50, 20, 20)) || !controller->unattended_blocked()) {
        return false;
    }
    blank();
    controller->set_unattended_task(12);
    button("Default/Terminal.png", 900, 120);
    if (!step("UnattendedRA4Entry", "UnattendedRA4Home", asst::Rect(800, 50, 420, 310))) {
        return false;
    }
    blank();
    label(0, 620, 413, 200);
    if (!step("UnattendedRA4Home", "UnattendedReclamationMode", asst::Rect(610, 400, 215, 65))) {
        return false;
    }
    blank();
    label(1, 580, 240, 210);
    if (!step("UnattendedReclamationMode", "UnattendedRA4Select", asst::Rect(570, 230, 225, 65))) {
        return false;
    }
    blank();
    label(2, 810, 491, 260);
    if (!step("UnattendedRA4Select", "UnattendedRA4Enter", asst::Rect(800, 481, 280, 65))) {
        return false;
    }
    blank();
    label(3, 440, 252, 120);
    if (!step("UnattendedRA4Enter", "UnattendedRA4MapCard", asst::Rect(430, 240, 150, 65))) {
        return false;
    }
    blank();
    label(4, 1060, 593, 140);
    if (!step("UnattendedRA4MapCard", "UnattendedRA4Open", asst::Rect(1050, 590, 155, 58))) {
        return false;
    }
    blank();
    label(6, 595, 660, 120);
    device.expected_click = asst::Rect(590, 650, 140, 64);
    controller->set_unattended_anchor("RelaunchAnchor@RA@RA4-FinishConstruction");
    if (!controller->click(asst::Rect(600, 670, 60, 20))) {
        return false;
    }
    blank();
    label(4, 1060, 593, 140);
    if (!step("UnattendedRA4MapCard", "UnattendedRA4Open", asst::Rect(1050, 590, 155, 58))) {
        return false;
    }
    controller->set_unattended_task(13);
    device.expected_click.reset();
    controller->set_unattended_anchor("UnattendedRA4Open");
    if (controller->click(asst::Rect(1060, 610, 40, 15)) || !controller->unattended_blocked()) {
        return false;
    }
    controller->set_unattended_task(14);
    blank();
    label(3, 440, 252, 120);
    if (!step("UnattendedRA4Enter", "UnattendedRA4MapCard", asst::Rect(430, 240, 150, 65))) {
        return false;
    }
    blank();
    label(4, 1060, 593, 140);
    label(5, 970, 145, 160);
    device.expected_click.reset();
    controller->set_unattended_anchor("UnattendedRA4Open");
    if (controller->click(asst::Rect(1060, 610, 40, 15)) || !controller->unattended_blocked()) {
        return false;
    }
    controller->set_unattended_task(15);
    blank();
    button("Roguelike@ExitThenAbandon.png", 21, 9);
    controller->set_unattended_anchor("Mizuki@Roguelike@MissionCompletedFlag");
    if (controller->click(asst::Rect(630, 630, 1, 1)) || !controller->unattended_blocked()) {
        return false;
    }
    controller->set_unattended_task(16);
    controller->mark_unattended_battle_ended();
    controller->set_unattended_anchor("Mizuki@Roguelike@MissionCompletedFlag");
    if (controller->click(asst::Rect(630, 630, 1, 1)) || !controller->unattended_blocked()) {
        return false;
    }
    controller->set_unattended_task(17);
    controller->mark_unattended_battle_ended();
    controller->set_unattended_anchor("Mizuki@Roguelike@MissionCompletedFlag");
    label(7, 28, 515, 250);
    if (!step("Mizuki@Roguelike@MissionCompletedFlag", "Mizuki@Roguelike@ClickToDrops", asst::Rect(630, 630, 1, 1)) ||
        !controller->click(asst::Rect(630, 630, 1, 1)) || controller->click(asst::Rect(630, 630, 1, 1)) ||
        !controller->unattended_blocked()) {
        return false;
    }
    controller->set_unattended_task(18);
    blank();
    button("Mizuki@Roguelike@GetDropLeave.png", 950, 248);
    button("Mizuki@Roguelike@GetDrop1.png", 34, 500);
    if (!step("UnattendedMizukiEntry", "UnattendedMizukiRewards", std::nullopt) ||
        !step("UnattendedMizukiRewards", "Mizuki@Roguelike@GetDrop1", asst::Rect(24, 490, 250, 140))) {
        return false;
    }
    device.expected_click.reset();
    controller->set_unattended_task(0);
    return true;
}

bool settlement_queue(asst::Assistant& assistant, ReplayDevice& device, const char* atlas_path, bool unattended)
{
    const auto atlas = cv::imread(atlas_path);
    if (atlas.size() != cv::Size(300, 384)) {
        return false;
    }
    const auto params = unattended ? R"({"theme":"RelaunchAnchor","mode":48,"unattended":true,"client_type":"YoStarKR"})"
                                   : R"({"theme":"RelaunchAnchor","mode":48,"client_type":"YoStarKR"})";
    const int ra = AsstAppendTask(&assistant, "Reclamation", params);
    const int later = AsstAppendTask(&assistant, "Reclamation", R"({"theme":"RelaunchAnchor","mode":16})");
    constexpr auto request = R"({"stop_after_settlement":true})";
    if (!ra || !later || AsstSetTaskParams(&assistant, ra, request)) {
        return false;
    }
    auto task = std::dynamic_pointer_cast<asst::ReclamationTask>(assistant.m_tasks_list.front().second);
    auto spare = std::dynamic_pointer_cast<asst::ReclamationTask>(assistant.m_tasks_list.back().second);
    const std::string open = unattended ? "UnattendedRA4Open" : "RelaunchAnchor@RA@RA4-OpenConstruction";
    const std::string finish = "RelaunchAnchor@RA@RA4-FinishConstruction";
    auto& steps = *task->m_reclamation_task_ptr;
    steps.set_retry_times(0).set_ignore_error(false);
    steps.set_tasks({ open }).set_task_delay(0);
    steps.override_next(open, { finish });
    steps.override_next(finish, { open });
    spare->m_reclamation_task_ptr->set_tasks({ "Stop" });
    const auto before = device.clicks;
    bool requested = false;
    device.before_capture = [&] {
        device.frame = cv::Mat(720, 1280, CV_8UC3, cv::Scalar::all(28));
        const auto label = [&](int row, int x, int y, int width) {
            atlas(cv::Rect(0, row * 48, width, 48)).copyTo(device.frame(cv::Rect(x, y, width, 48)));
        };
        if (device.clicks == before + 1) {
            if (!requested) {
                requested = !AsstSetTaskParams(&assistant, later, request) && AsstSetTaskParams(&assistant, ra, request);
            }
            label(6, 595, 660, 120);
            device.expected_click = asst::Rect(590, 650, 140, 64);
        }
        else {
            label(3, 990, 180, 120);
            label(4, 1060, 593, 140);
            device.expected_click = asst::Rect(1050, 590, 155, 58);
        }
    };
    const bool started = AsstStart(&assistant);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (AsstRunning(&assistant)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            AsstStop(&assistant);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    device.before_capture = {};
    device.expected_click.reset();
    return started && requested && task->settlement_confirmed() && !spare->m_running && device.clicks == before + 2;
}

bool evidence_replay(asst::Assistant& assistant, ReplayDevice& device, const char* atlas_path)
{
    auto atlas = cv::imread(atlas_path);
    if (atlas.empty()) {
        return false;
    }
    auto run = [&](int row) {
        device.frame = cv::Mat(720, 1280, CV_8UC3, cv::Scalar::all(28));
        atlas(cv::Rect(0, row * 48, 260, 48)).copyTo(device.frame(cv::Rect(620, 413, 260, 48)));
        const auto id = AsstAppendTask(&assistant, "UnattendedProbe", R"({"probe":"RA4","client_type":"YoStarKR"})");
        if (!id || !AsstStart(&assistant)) {
            return 0;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (AsstRunning(&assistant)) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return id;
    };
    auto disabled = run(0);
    if (!disabled || AsstGetRecognitionEvidence(&assistant, disabled, nullptr, 0) != 0 ||
        !AsstSetInstanceOption(&assistant, 1001, "1")) {
        return false;
    }
    const auto matched = run(0);
    const auto missed = run(7);
    if (!matched || !missed || !AsstStop(&assistant)) {
        return false;
    }
    const auto before = device.captures;
    for (auto id : { matched, missed }) {
        unsigned char untouched = 77;
        const auto size = AsstGetRecognitionEvidence(&assistant, id, &untouched, 1);
        if (size < 256 || size > 2 * 1024 * 1024 || untouched != 77) {
            return false;
        }
        std::vector<unsigned char> packet(size);
        if (AsstGetRecognitionEvidence(&assistant, id, packet.data(), packet.size()) != size) {
            return false;
        }
        const auto separator = std::find(packet.begin(), packet.end(), '\n');
        if (separator == packet.end()) {
            return false;
        }
        const auto header = json::parse(std::string(packet.begin(), separator));
        const auto frame = cv::imdecode(std::vector<unsigned char>(separator + 1, packet.end()), cv::IMREAD_COLOR);
        if (!header || header->get("taskID", 0) != id || header->get("ocr", json::array()).empty() ||
            header->get("matched", "") != (id == matched ? "UnattendedReclamationMode" : "") ||
            frame.size() != cv::Size(1280, 720)) {
            return false;
        }
        const auto label = frame(cv::Rect(620, 413, 260, 48));
        if (cv::norm(label, atlas(cv::Rect(0, (id == matched ? 0 : 7) * 48, 260, 48)), cv::NORM_L1) /
                (label.total() * label.channels()) >
            3) {
            return false;
        }
    }
    return before == device.captures && AsstGetRecognitionEvidence(&assistant, disabled, nullptr, 0) == 0;
}

}

int main(int argc, char** argv)
{
    if (argc < 7 || (argc - 4) % 3 != 0 || !AsstSetUserDir(argv[1]) || !AsstLoadResource(argv[2]) ||
        !AsstLoadResource(argv[3])) {
        return 2;
    }
    asst::Assistant assistant;
    auto device = std::make_shared<ReplayDevice>();
    assistant.ctrler()->m_controller = device;
    assistant.ctrler()->m_scale_proxy =
        std::make_shared<asst::ControlScaleProxy>(device, asst::ControllerType::Adb, nullptr);
    if (assistant.append_task("UnattendedProbe", R"({"probe":"Mizuki","client_type":"YoStarEN"})") ||
        assistant.append_task("UnattendedProbe", R"({"probe":"Tales","client_type":"YoStarKR"})") ||
        assistant.append_task(
            "Reclamation",
            R"({"unattended":true,"theme":"Tales","mode":0,"client_type":"YoStarKR"})") ||
        assistant.append_task("StartUp", R"({"unattended":true,"client_type":"YoStarKR","account_name":"test"})")) {
        return 1;
    }
    device->frame = cv::Mat::zeros(720, 1280, CV_8UC3);
    assistant.ctrler()->set_unattended_task(8);
    assistant.ctrler()->set_unattended_anchor("UnattendedTitle");
    if (assistant.ctrler()->click(asst::Point(120, 180)) || !assistant.ctrler()->unattended_blocked()) {
        return 1;
    }
    assistant.ctrler()->set_unattended_task(0);
    asst::ProcessTask process(nullptr, &assistant, "unattended-replay");
    asst::ProcessTask::ActionGuard guard;
    for (const auto* name : { "Mizuki@Roguelike@ExitThenAbandon",
                              "NormalBattleAbandon",
                              "RoguelikeBattleExitBegin",
                              "RelaunchAnchor@RA@RA4-Exit",
                              "RelaunchAnchor@RA@RA4-ExitSettleNow" }) {
        assistant.ctrler()->set_unattended_task(5);
        asst::ProcessTask::HitDetail hit;
        hit.task_ptr = asst::Task.get(name);
        if (!hit.task_ptr || process.run_task(hit, guard) != asst::ProcessTask::NodeStatus::InternalError ||
            !assistant.ctrler()->unattended_blocked()) {
            return 1;
        }
    }
    assistant.ctrler()->set_unattended_task(0);
    bool all_ok = true;
    for (int i = 4; i < argc; i += 3) {
        if (std::string_view(argv[i]).starts_with("MizukiInvest")) {
            all_ok &= mizuki_investment(assistant, *device, argv[i], read_frame(argv[i + 1]), read_frame(argv[i + 2]));
            continue;
        }
        if (std::string_view(argv[i]) == "MizukiBattleDetail" || std::string_view(argv[i]) == "MizukiBattleReenter") {
            device->frame = read_frame(argv[i + 2]);
            const bool cold = std::string_view(argv[i]) == "MizukiBattleDetail";
            const bool success = !device->frame.empty() && mizuki_battle_detail(assistant, *device, cold, argv[i + 1]);
            std::cout << "PROBE " << argv[i] << " " << argv[i + 1] << " => " << (success ? "passed" : "failed")
                      << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "MizukiBattleChanged") {
            const auto initial = read_frame(argv[i + 1]);
            const auto changed = read_frame(argv[i + 2]);
            if (initial.empty() || changed.empty()) {
                return 2;
            }
            const int captures = device->captures;
            device->before_capture = [&] {
                device->frame = device->captures == captures + 1 ? initial : changed;
            };
            const bool success = mizuki_battle_detail(assistant, *device, false, "blocked");
            device->before_capture = {};
            std::cout << "PROBE MizukiBattleChanged => " << (success ? "passed" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        const std::string_view scenario = argv[i];
        if (scenario == "MizukiVictoryRepeat" || scenario == "MizukiVictoryInterrupt") {
            const bool success = mizuki_victory_sequence(
                assistant, *device, read_frame(argv[i + 1]), read_frame(argv[i + 2]), scenario == "MizukiVictoryRepeat");
            std::cout << "PROBE " << argv[i] << " => " << (success ? "passed" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "MizukiVictory") {
            device->frame = read_frame(argv[i + 2]);
            device->expected_click = asst::Rect(630, 630, 1, 1);
            const auto before = device->clicks;
            auto controller = assistant.ctrler();
            controller->set_unattended_task(22);
            controller->set_unattended_anchor("Mizuki@Roguelike@MissionCompletedFlag");
            const bool cold = std::string_view(argv[i + 1]) == "cold";
            if (!cold) {
                controller->mark_unattended_battle_ended();
            }
            const bool allowed = std::string_view(argv[i + 1]) == "matched";
            asst::RoguelikeTask roguelike(nullptr, &assistant);
            roguelike.unattended = true;
            if (!roguelike.set_params(
                    json::object { { "theme", "Mizuki" },
                                   { "mode", 0 },
                                   { "client_type", "YoStarKR" },
                                   { "unattended", true } })) {
                return 2;
            }
            auto& step = *roguelike.m_roguelike_task_ptr;
            step.set_retry_times(0);
            asst::ProcessTask::ActionGuard guard;
            const auto [status, hit] =
                step.find_and_run_task(step.m_next_override.at("Mizuki@Roguelike@MissionCompletedFlag"), guard);
            const bool success =
                (allowed ? hit && hit->name == "Mizuki@Roguelike@ClickToDrops" &&
                               status == asst::ProcessTask::NodeStatus::Success
                         : controller->unattended_blocked() || status == asst::ProcessTask::NodeStatus::TerminalScreen) &&
                device->clicks == before + allowed;
            std::cout << "PROBE MizukiVictory " << argv[i + 1] << " => " << (success ? "passed" : "failed")
                      << std::endl;
            device->expected_click.reset();
            controller->set_unattended_task(0);
            all_ok &= success;
            continue;
        }
        const std::string test = argv[i];
        if (test.starts_with("MizukiTransit")) {
            const bool give_up = test == "MizukiTransitGiveUp" || test == "MizukiTransitGiveUpAnimation";
            const bool animate = test == "MizukiTransitAnimation" || test == "MizukiTransitGiveUpAnimation";
            const bool initial_recruit = test == "MizukiTransitStartRecruit";
            const auto previous = give_up                            ? "Mizuki@Roguelike@StageEncounterGiveUpRecruitConfirm"
                                  : test == "MizukiTransitMap"       ? "Mizuki@Roguelike@GetDropCompleted"
                                  : test == "MizukiTransitVertical"  ? "Mizuki@Roguelike@StageVerticalConfirmEncounter"
                                  : test == "MizukiTransitEncounter" ? "Mizuki@Roguelike@StageEncounterEnter"
                                  : initial_recruit                  ? "Mizuki@StartExplore@Roguelike@ChooseOperConfirm"
                                                                     : "Mizuki@Roguelike@ChooseOperConfirm";
            device->frame = read_frame(argv[animate ? i + 1 : i + 2]);
            const cv::Mat next = animate ? read_frame(argv[i + 2]) : cv::Mat {};
            const auto expected = animate ? (give_up ? "reward-completed" : "reveal") : argv[i + 1];
            const bool success = !device->frame.empty() && (!animate || !next.empty()) &&
                                 mizuki_transition(assistant, *device, previous, expected, next);
            std::cout << "PROBE " << test << " => " << (success ? "passed" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "MizukiCatalog") {
            device->frame = read_frame(argv[i + 2]);
            const bool success = !device->frame.empty() && mizuki_catalog(assistant, *device, argv[i + 1]);
            std::cout << "PROBE MizukiCatalog " << argv[i + 1] << " => " << (success ? "passed" : "failed")
                      << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "MizukiCatalogChanged") {
            const auto initial = read_frame(argv[i + 1]);
            const auto changed = read_frame(argv[i + 2]);
            if (initial.empty() || changed.empty()) {
                return 2;
            }
            const int captures = device->captures;
            device->before_capture = [&] { device->frame = device->captures == captures + 1 ? initial : changed; };
            const bool success = mizuki_catalog(assistant, *device, "blocked");
            device->before_capture = {};
            std::cout << "PROBE MizukiCatalogChanged => " << (success ? "passed" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "MizukiStartRecruit") {
            const bool success =
                mizuki_start_recruit(assistant, *device, read_frame(argv[i + 1]), read_frame(argv[i + 2]));
            std::cout << "PROBE MizukiStartRecruit => " << (success ? "passed" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "RA4Queue") {
            const bool success = settlement_queue(assistant, *device, argv[i + 2], false) &&
                                 settlement_queue(assistant, *device, argv[i + 2], true);
            std::cout << "PROBE RA4Queue => " << (success ? "matched" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "Evidence") {
            const bool success = evidence_replay(assistant, *device, argv[i + 2]);
            std::cout << "PROBE Evidence => " << (success ? "matched" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        if (std::string_view(argv[i]) == "Synthetic") {
            const bool success = synthetic_route(assistant, *device, argv[i + 2]);
            std::cout << "PROBE Synthetic => " << (success ? "matched" : "failed") << std::endl;
            all_ok &= success;
            continue;
        }
        device->frame = read_frame(argv[i + 2]);
        if (device->frame.empty()) {
            return 2;
        }
        const std::string probe = argv[i];
        if (probe == "TalesRecoveryFlow") {
            asst::ReclamationTask ra(nullptr, &assistant);
            auto& steps = *ra.m_reclamation_task_ptr;
            const auto ready = device->frame.clone();
            const auto before = device->clicks;
            const bool expected = std::string_view(argv[i + 1]) == "matched";
            int captures = 0;
            device->before_capture = [&] {
                ++captures;
                device->frame = captures <= 21 ? cv::Mat::zeros(720, 1280, CV_8UC3) : ready;
            };
            device->expected_click = asst::Rect(506, 609, 272, 111);
            steps.set_tasks({ "Tales@RA@PNS-SkipToCalc-CalcOrNextDay" }).set_task_delay(0);
            steps.override_next("Tales@RA@PNS-RecoveredBelowLimit", {});
            const bool success = steps.run();
            device->before_capture = {};
            device->expected_click.reset();
            std::cout << "PROBE TalesRecoveryFlow => " << (success ? "matched" : "unknown")
                      << " frames " << captures << " inputs " << device->clicks - before << std::endl;
            all_ok &= success == expected && (expected ? captures >= 23 && device->clicks == before + 1
                                                        : captures == 42 && device->clicks == before);
            continue;
        }
        if (probe == "RA4Return" || probe == "TalesRecoveryTitle" || probe == "TalesRecoveryContinue") {
            asst::ReclamationTask ra(nullptr, &assistant);
            const auto before = device->clicks;
            std::string outcome;
            if (probe == "RA4Return") {
                outcome = ra.confirm_settlement() ? "matched" : "unknown";
                all_ok &= before == device->clicks;
            }
            else if (probe == "TalesRecoveryTitle") {
                auto hit = process.find_first({ "Tales@RA@PNS-RecoverSettlement" });
                outcome = hit.task_ptr ? "matched" : "unknown";
                all_ok &= before == device->clicks;
            }
            else {
                auto& steps = *ra.m_reclamation_task_ptr;
                steps.set_retry_times(0);
                device->expected_click = asst::Rect(506, 609, 272, 111);
                const auto [status, hit] = steps.find_and_run_task({ "Tales@RA@PNS-RecoveredBelowLimit" }, guard);
                outcome = !hit ? "unknown" : status == asst::ProcessTask::NodeStatus::Success ? "matched" : "blocked";
                all_ok &= device->clicks - before == (outcome == "matched");
                device->expected_click.reset();
            }
            std::cout << "PROBE " << probe << " => " << outcome << std::endl;
            all_ok &= outcome == argv[i + 1];
            continue;
        }
        if (probe == "PopupClose") {
            auto controller = assistant.ctrler();
            controller->set_unattended_task(20);
            process.set_retry_times(0);
            const auto before = device->clicks;
            const bool expected = std::string_view(argv[i + 1]) == "matched";
            if (expected) {
                device->expected_click = asst::Rect(1100, 12, 180, 175);
            }
            const auto [status, task] = process.find_and_run_task({ "UnattendedPopupClose" }, guard);
            const bool clicked = status == asst::ProcessTask::NodeStatus::Success && device->clicks == before + 1;
            std::cout << "PROBE PopupClose => " << (clicked ? "matched" : "blocked") << std::endl;
            all_ok &= expected == clicked;
            if (expected) {
                const auto hit = process.find_first({ "UnattendedPopupClose" });
                device->expected_click = hit.rect;
                all_ok &= controller->click(asst::Rect(900, 375, 20, 20)) && device->clicks == before + 2;
            }
            device->expected_click.reset();
            controller->set_unattended_task(0);
            continue;
        }
        if (probe == "BattleInput") {
            auto controller = assistant.ctrler();
            controller->set_unattended_task(6);
            controller->set_unattended_anchor("UnattendedTitle");
            controller->set_unattended_battle(true);
            const int before = device->swipes;
            const bool expected = std::string_view(argv[i + 1]) == "matched";
            device->allow_swipe = expected;
            const bool swiped = controller->swipe(asst::Point(400, 350), asst::Point(500, 350));
            device->allow_swipe = false;
            all_ok &= swiped == expected && device->swipes == before + expected;
            std::cout << "PROBE BattleInput => " << (swiped ? "matched" : "blocked") << '\n';
            controller->set_unattended_task(0);
            continue;
        }
        std::string matched;
        asst::UnattendedProbeTask task(
            [&](asst::AsstMsg msg, const json::value& detail, void*) {
                if (msg == asst::AsstMsg::SubTaskExtraInfo) {
                    matched = detail.get("details", "screen", "");
                    if (detail.get("what", "") == "UnattendedBlocked") {
                        matched = "blocked";
                    }
                }
            },
            &assistant);
        if (!task.set_params(json::object { { "client_type", "YoStarKR" }, { "probe", probe } })) {
            return 2;
        }
        const bool success = task.run();
        std::string outcome = success ? "matched" : matched == "blocked" ? "blocked" : "unknown";
        std::cout << "PROBE " << probe << " => " << outcome << " " << matched << '\n';
        all_ok &= outcome == argv[i + 1];
        if (outcome == "blocked") {
            assistant.ctrler()->set_unattended_task(3);
            assistant.ctrler()->set_unattended_anchor("RoguelikeAuthenticationFailed");
            if (assistant.ctrler()->click(asst::Point(1100, 560)) || !assistant.ctrler()->unattended_blocked()) {
                return 1;
            }
            assistant.ctrler()->set_unattended_task(0);
        }
    }
    return all_ok ? 0 : 1;
}
