// Included by unattended_probe_replay.cpp to share its mock controller and real resource loader.
bool mizuki_investment(
    asst::Assistant& assistant,
    ReplayDevice& device,
    std::string_view scenario,
    const cv::Mat& limit,
    const cv::Mat& after)
{
    if (limit.empty() || after.empty()) {
        return false;
    }
    const bool ordinary = scenario == "MizukiInvestOrdinary";
    const auto clicks = device.clicks;
    std::optional<int> count, balance;
    asst::RoguelikeTask roguelike(
        [&](asst::AsstMsg, const json::value& info, asst::Assistant*) {
            if (info.get("what", "") == "RoguelikeInvestment") {
                count = info.get("details", "count", -1);
                balance = info.get("details", "deposit", -1);
            }
        },
        &assistant);
    roguelike.unattended = !ordinary;
    if (!roguelike.set_params(
            json::object { { "theme", "Mizuki" },
                           { "mode", 0 },
                           { "client_type", "YoStarKR" },
                           { "unattended", !ordinary } })) {
        return false;
    }
    const auto controller = assistant.ctrler();
    controller->set_unattended_task(ordinary ? 0 : 107);
    controller->set_unattended_anchor("Mizuki@Roguelike@StageTraderInvestConfirm");
    cv::Mat active = cv::Mat::zeros(limit.size(), limit.type());
    const auto& button = asst::TemplResource::get_instance().get_templ("Roguelike@StageTraderInvestConfirm.png");
    button.copyTo(active(cv::Rect(902, 471, button.cols, button.rows)));
    cv::putText(active, "178", { 593, 382 }, cv::FONT_HERSHEY_SIMPLEX, 1.2, { 255, 255, 255 }, 2, cv::LINE_AA);
    auto covered = limit.clone();
    covered(cv::Rect(635, 205, 70, 40)).setTo(cv::Scalar::all(0));
    auto overlapping = limit.clone();
    button.copyTo(overlapping(cv::Rect(902, 471, button.cols, button.rows)));
    int expected_clicks = 5;
    bool expect_blocked = false;
    bool expect_balance = true;
    std::vector<cv::Mat> transition { limit };
    if (scenario == "MizukiInvestAlreadyLimited" || ordinary) {
        expected_clicks = 0;
    }
    else if (scenario == "MizukiInvestOverlap") {
        transition = { overlapping };
    }
    else if (scenario == "MizukiInvestPartialLimit") {
        overlapping(cv::Rect(507, 418, 242, 149)).setTo(cv::Scalar::all(0));
        transition = { overlapping };
        expect_balance = false;
        expect_blocked = true;
    }
    else if (scenario == "MizukiInvestDelayed") {
        expected_clicks = 0;
        transition = { covered, limit };
    }
    else if (scenario == "MizukiInvestOutlier" || scenario == "MizukiInvestInitialOutlier") {
        auto misread = covered.clone();
        cv::putText(misread, "783", { 637, 238 }, cv::FONT_HERSHEY_SIMPLEX, 0.8, { 255, 255, 255 }, 2);
        if (scenario == "MizukiInvestInitialOutlier") {
            expected_clicks = 0;
            transition = { misread, limit };
        }
        else {
            transition = { misread, misread, limit };
        }
    }
    else if (scenario == "MizukiInvestUnreadable") {
        expected_clicks = 0;
        expect_balance = false;
        transition = { covered };
    }
    else if (scenario == "MizukiInvestExhausted") {
        expect_balance = false;
        transition.assign(7, covered);
        transition.push_back(limit);
    }
    else if (scenario == "MizukiInvestProtected" || scenario == "MizukiInvestReplaced") {
        expect_balance = false;
        expect_blocked = true;
        if (scenario == "MizukiInvestProtected") {
            expected_clicks = 0;
            transition = { active, after };
        }
        else {
            auto authentication = after.clone();
            cv::putText(authentication, "999", { 637, 238 }, cv::FONT_HERSHEY_SIMPLEX, 0.8, { 255, 255, 255 }, 2);
            transition = { covered, covered, authentication };
        }
    }
    else if (scenario != "MizukiInvestLimit") {
        return false;
    }

    size_t cursor = 0;
    device.before_capture = [&] {
        if (device.clicks - clicks < expected_clicks) {
            device.frame = active;
            device.expected_click = asst::Rect(850, 470, 300, 45);
        }
        else {
            device.frame = transition[std::min(cursor++, transition.size() - 1)];
            device.expected_click.reset();
        }
    };
    const bool ran = roguelike.m_invest_ptr->run();
    device.before_capture = {};
    bool ok = ran == expect_balance && controller->unattended_blocked() == expect_blocked &&
              device.clicks == clicks + expected_clicks;
    ok &= expect_balance ? count == expected_clicks && balance == 183 : !count && !balance;
    if (ok && expect_balance) {
        asst::ProcessTask step(nullptr, &assistant, "invest-exit");
        asst::ProcessTask::ActionGuard guard;
        step.set_retry_times(0);
        std::shared_ptr<const asst::TaskInfo> node = asst::Task.get("Mizuki@Roguelike@StageTraderInvestConfirm");
        auto advance = [&](std::string_view expected, const cv::Mat& frame, std::optional<asst::Rect> button_rect) {
            device.frame = frame;
            device.expected_click = button_rect;
            auto [status, hit] = step.find_and_run_task(node->next, guard);
            node = hit;
            return node && node->name.ends_with(expected) && status == asst::ProcessTask::NodeStatus::Success;
        };
        ok = advance("@StageTraderInvestSystemError", limit, {}) &&
             advance("@StageTraderInvestCancel", limit, asst::Rect(507, 418, 242, 149)) &&
             advance("@StageTraderInvestSystemLeave", after, asst::Rect(682, 420, 245, 143)) &&
             device.clicks == clicks + expected_clicks + 2 && !controller->unattended_blocked();
    }
    std::cout << "PROBE " << scenario << " deposit " << balance.value_or(-1) << " count " << count.value_or(-1)
              << " clicks " << device.clicks - clicks << " => " << (ok ? "passed" : "failed") << std::endl;
    controller->set_unattended_task(0);
    device.expected_click.reset();
    return ok;
}
