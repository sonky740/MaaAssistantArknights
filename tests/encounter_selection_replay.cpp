#include "Assistant.h"
#include "AsstCaller.h"
#include "Config/Roguelike/RoguelikeStageEncounterConfig.h"
#include "Config/TaskData.h"
#include "Config/TemplResource.h"
#include "Controller/Controller.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSession.h"
#include "Task/Roguelike/RoguelikeStageEncounterTaskPlugin.h"

#include <filesystem>
#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

enum class Fault
{
    None,
    ChangedPage,
    CaptureFailed,
    OptionFailed,
    ConfirmationFailed,
    DirectTransition,
    NoAnchors,
    CollectionDetailStuck,
    CollectionDetailDifferentPage,
    CollectionDetailReopened,
    CollectionDetailAfterOption,
    CollectionDetailAuthOnClose,
    CollectionDetailAfterIntro,
};

struct Scenario
{
    int missed_options;
    int missed_confirmations;
    Fault fault = Fault::None;
    int pages = 1;
    bool blackflow_route = false;
};

struct UnexpectedInput
{
};

class SelectionController final : public asst::ControllerAPI
{
public:
    SelectionController(const std::string& theme, const cv::Mat& button, const cv::Mat& hp, bool fixed)
    {
        page = cv::Mat::zeros(720, 1280, CV_8UC3);
        dialogue = page.clone();
        if (fixed) {
            hp.copyTo(page(cv::Rect(120, 15, hp.cols, hp.rows)));
        }
        other_page = page.clone();
        cv::RNG rng(42);
        if (fixed) {
            const auto rect = asst::Task.get(theme + "@Roguelike@OptionChoose1-1")->specific_rect;
            option_rect = cv::Rect(rect.x, rect.y, rect.width, rect.height);
            auto strip = page(option_rect);
            rng.fill(strip, cv::RNG::UNIFORM, 0, 255);
        }
        else {
            const auto header = asst::Task.get(theme + "@RoguelikeEncounterOptionAnalyzer-Option")->specific_rect;
            cv::Mat strip = page(cv::Rect(header.x, 288, header.width, header.height));
            rng.fill(strip, cv::RNG::UNIFORM, 0, 255);
            option = { true, strip.clone(), "option", 288 };
            option_rect = theme == "JieGarden"
                              ? cv::Rect(1175, 288, 100, 43)
                              : cv::Rect(header.x + header.width / 2 + 100, 288 + header.height / 2, 1, 1);
        }
        pressed = page.clone();
        confirmation_rect = cv::Rect(1280 - button.cols - 8, 190, button.cols, button.rows);
        button.copyTo(pressed(confirmation_rect));
    }

    void set_layout(
        const std::string& theme,
        int rows,
        int chosen,
        int visible,
        const cv::Mat& marker,
        const cv::Mat& button,
        int first_visible = 1,
        int vision = 0)
    {
        page = other_page.clone();
        for (int i = 1; i <= rows; ++i) {
            const auto rect =
                asst::Task.get(theme + "@Roguelike@OptionChoose" + std::to_string(rows) + "-" + std::to_string(i))
                    ->specific_rect;
            if (i == chosen) {
                option_rect = cv::Rect(rect.x, rect.y, rect.width, rect.height);
            }
            if (i >= first_visible && i < first_visible + visible) {
                marker.copyTo(page(cv::Rect(1180, rect.y + (rect.height - marker.rows) / 2, marker.cols, marker.rows)));
            }
        }
        if (vision) {
            cv::putText(
                page,
                std::to_string(vision),
                { 625, 36 },
                cv::FONT_HERSHEY_SIMPLEX,
                1.25,
                cv::Scalar(255, 255, 255),
                2,
                cv::LINE_AA);
        }
        pressed = page.clone();
        button.copyTo(pressed(confirmation_rect));
    }

    void reset(Scenario scenario)
    {
        current = scenario;
        saw_failed_reconnect = false;
        showing_confirmation = false;
        showing_collection_detail = false;
        collection_closes = 0;
        battle_enters = 0;
        options = confirms = followups = unexpected = frames_after_click = disabled_options = 0;
        detail_frames = 0;
        previous_options = previous_confirms = 0;
    }

    bool screencap(cv::Mat& image, bool reconnect) override
    {
        if (!first_capture.empty()) {
            first_capture.copyTo(image);
            first_capture.release();
            return true;
        }
        if (options > 0 && current.fault == Fault::CaptureFailed) {
            saw_failed_reconnect |= reconnect;
            return false;
        }
        showing_confirmation = false;
        showing_collection_detail =
            !collection_detail.empty() &&
            ((collection_closes == 0 && (options > 0 || current.fault != Fault::CollectionDetailAfterOption) &&
              (intro_frames == 0 || current.fault != Fault::CollectionDetailAfterIntro)) ||
             current.fault == Fault::CollectionDetailStuck ||
             (options > 0 && current.fault == Fault::CollectionDetailReopened));
        if (showing_collection_detail) {
            const bool protected_screen = current.fault == Fault::CollectionDetailAuthOnClose && ++detail_frames > 2;
            (protected_screen ? other_page : collection_detail).copyTo(image);
            return true;
        }
        if (intro_frames > 0 && options == 0) {
            --intro_frames;
            intro_page.copyTo(image);
            return true;
        }
        if (confirms > 0 && !after_confirmation.empty()) {
            after_confirmation.copyTo(image);
            return true;
        }
        // A confirmation can first appear on a later screenshot after the last allowed click.
        if (options > 0 && current.fault == Fault::DirectTransition) {
            dialogue.copyTo(image);
        }
        else if (
            current.fault == Fault::NoAnchors || current.fault == Fault::CollectionDetailDifferentPage ||
            (options > 0 && current.fault == Fault::ChangedPage)) {
            other_page.copyTo(image);
        }
        else if (
            options - previous_options > current.missed_options &&
            confirms - previous_confirms <= current.missed_confirmations && ++frames_after_click > 1) {
            showing_confirmation = true;
            pressed.copyTo(image);
        }
        else {
            page.copyTo(image);
            if (confirms - previous_confirms > current.missed_confirmations) {
                previous_options = options;
                previous_confirms = confirms;
            }
        }
        return true;
    }

    bool click(const asst::Point& point) override
    {
        const cv::Point p(point.x, point.y);
        if (showing_collection_detail) {
            if (!cv::Rect(620, 450, 40, 40).contains(p)) {
                if (count_blocked_options && option_rect.contains(p)) {
                    ++options;
                    return true;
                }
                ++unexpected;
                return false;
            }
            ++collection_closes;
            if (current.fault == Fault::CollectionDetailAfterOption && current.missed_options == 0) {
                frames_after_click = 1;
            }
            return true;
        }
        if (showing_confirmation) {
            if (!confirmation_rect.contains(p)) {
                ++unexpected;
                return false;
            }
            ++confirms;
            return confirms - previous_confirms <= 2 && current.fault != Fault::ConfirmationFailed;
        }
        if (disabled_option_rect.contains(p)) {
            ++disabled_options;
            return true;
        }
        if (battle_entry_rect.contains(p)) {
            ++battle_enters;
            return true;
        }
        if (option_rect.contains(p)) {
            ++options;
            frames_after_click = 0;
            if (options - previous_options > 2) {
                throw UnexpectedInput {};
            }
            return current.fault != Fault::OptionFailed;
        }
        if (cv::Rect(635, 355, 11, 11).contains(p)) {
            ++followups;
            return true;
        }
        ++unexpected;
        return false;
    }

    bool connect(const std::string&, const std::string&, const std::string&) override { return false; }

    bool inited() const noexcept override { return true; }

    const std::string& get_uuid() const override { return uuid; }

    size_t get_pipe_data_size() const noexcept override { return 0; }

    size_t get_version() const noexcept override { return 0; }

    bool start_game(const std::string&) override { return false; }

    bool stop_game(const std::string&) override { return false; }

    bool input(const std::string&) override { return false; }

    bool swipe(const asst::Point&, const asst::Point&, int, asst::SwipeExtraDirection, double, double, bool) override
    {
        if (current.blackflow_route && options == 0) {
            return true;
        }
        ++unexpected;
        throw UnexpectedInput {};
    }

    bool inject_input_event(const asst::InputEvent&) override { return false; }

    bool press_esc() override { return false; }

    asst::ControlFeat::Feat support_features() const noexcept override { return {}; }

    std::pair<int, int> get_screen_res() const noexcept override { return { 1280, 720 }; }

    asst::RoguelikeEncounterOptionAnalyzer::Option option;
    bool saw_failed_reconnect = false;
    int options = 0, confirms = 0, followups = 0, unexpected = 0;
    int collection_closes = 0, disabled_options = 0, battle_enters = 0;
    bool count_blocked_options = false;

private:
    const std::string uuid = "offline";
    cv::Mat page, pressed, other_page, dialogue, collection_detail, first_capture, intro_page, after_confirmation;
    int intro_frames = 0;
    cv::Rect option_rect, confirmation_rect, disabled_option_rect, battle_entry_rect;
    Scenario current {};
    bool showing_confirmation = false;
    bool showing_collection_detail = false;
    int detail_frames = 0;
    int frames_after_click = 0;
    int previous_options = 0, previous_confirms = 0;
};

class SelectionPlugin final : public asst::RoguelikeStageEncounterTaskPlugin
{
public:
    using RoguelikeStageEncounterTaskPlugin::RoguelikeStageEncounterTaskPlugin;

    bool _run() override
    {
        if (use_initial_ocr) {
            return RoguelikeStageEncounterTaskPlugin::_run();
        }
        for (int page = 0; page < pages; ++page) {
            if (!event.empty()) {
                handle_single_event(event);
                if (dynamic_cast<asst::ProcessTask*>(m_task_ptr)->failure_requested()) {
                    return false;
                }
            }
            else if (!select_option_with_confirmation(0)) {
                return false;
            }
        }
        return true;
    }

    std::string event;
    int pages = 1;
    bool use_initial_ocr = false;
};

int main(int argc, char** argv)
{
    if ((argc != 6 && argc != 8 && argc != 9 && argc != 10 && argc != 11) || !AsstSetUserDir(argv[1]) ||
        !AsstLoadResource(argv[2]) || !AsstLoadResource(argv[3])) {
        return 2;
    }
    const std::string theme = argv[4];
    const auto button = cv::imread(argv[5]);
    auto config = std::make_shared<asst::RoguelikeConfig>();
    if (button.empty() || !config->verify_and_load_params(json::object { { "theme", theme }, { "mode", 0 } })) {
        return 2;
    }
    asst::Assistant assistant;
    const std::map<std::string, std::string> fixed_events { { "Phantom", "扎营" },
                                                            { "Mizuki", "悬高之葬" },
                                                            { "Sami", "度假胜地" } };
    const bool fixed = fixed_events.contains(theme);
    const auto hp = cv::imread(std::string(argv[2]) + "/resource/template/Roguelike/base/Roguelike@HpFlag.png");
    if (hp.empty()) {
        return 2;
    }
    auto backend = std::make_shared<SelectionController>(theme, button, hp, fixed);
    assistant.ctrler()->m_controller = backend;
    assistant.ctrler()->m_scale_proxy =
        std::make_shared<asst::ControlScaleProxy>(backend, asst::ControllerType::Adb, nullptr);
    int process_errors = 0;
    int auth_errors = 0;
    std::string recognized_event;
    auto cb = [&](asst::AsstMsg msg, const json::value& detail, asst::Assistant*) {
        if (msg == asst::AsstMsg::SubTaskError && detail.get("subtask", std::string()) == "ProcessTask") {
            ++process_errors;
            auth_errors += detail.get("what", std::string()) == "RoguelikeAuthenticationFailed";
        }
        if (msg == asst::AsstMsg::SubTaskExtraInfo && detail.get("what", std::string()) == "RoguelikeEvent") {
            recognized_event = detail.get("details", "name", std::string());
        }
    };
    asst::ProcessTask task(cb, &assistant, "Roguelike");
    const auto plugin = task.register_plugin<SelectionPlugin>(config, nullptr);
    plugin->set_retry_times(0);
    plugin->m_option_list = { backend->option };
    if (fixed) {
        plugin->event = fixed_events.at(theme);
    }
    const std::string trigger = theme + "@Roguelike@StageEncounterJudgeOption";
    const std::string followup = "Roguelike@StageEncounterJudgeClick";
    if (!task.override_next(trigger, { followup }) || !task.override_next(followup, {})) {
        return 2;
    }
    task.set_tasks({ trigger }).set_task_delay(0);
    if (argc == 8 && std::string_view(argv[7]) == "self-binding") {
        const auto battle = cv::imread(argv[6]);
        if (theme != "Phantom" || battle.size() != cv::Size(1280, 720)) {
            return 2;
        }
        plugin->event = "别打扰他们-战斗";
        const auto combat = asst::Task.get("Phantom@Roguelike@StageCombatOpsEnter");
        const auto emergency = asst::Task.get("Phantom@Roguelike@StageEmergencyOpsEnter");
        const auto trigger_task = asst::Task.get(trigger);
        auto choice = backend->page.clone();
        auto& templates = asst::TemplResource::get_instance();
        const auto header = templates.get_templ("Phantom@Roguelike@StageEncounterOptionUnknown.png");
        const auto reward = templates.get_templ("Phantom@Roguelike@StageEncounterFixedLayoutReward.png");
        const auto auth_title = templates.get_templ("RoguelikeAuthenticationFailed.png");
        if (header.empty() || reward.empty() || auth_title.empty()) {
            return 2;
        }
        header.copyTo(choice(cv::Rect(1102, 320, header.cols, header.rows)));
        reward.copyTo(choice(cv::Rect(1168, 343, reward.cols, reward.rows)));
        cv::Mat auth = cv::Mat::zeros(battle.size(), battle.type());
        auth_title.copyTo(auth(cv::Rect(390, 310, auth_title.cols, auth_title.rows)));
        task.set_terminal_screen("RoguelikeAuthenticationFailed");
        const auto select = asst::Task.get("Phantom@Roguelike@OptionChoose1-1")->specific_rect;
        backend->option_rect = { select.x, select.y, select.width, select.height };
        backend->confirmation_rect.y = select.y + (select.height - button.rows) / 2;
        backend->battle_entry_rect = { 1087, 424, 123, 121 };
        const cv::Rect title(879, 168, 265, 46);
        auto missing_title = battle.clone();
        missing_title(title).setTo(cv::Scalar::all(12));
        auto title_only = choice.clone();
        battle(title).copyTo(title_only(title));
        auto late_entry = battle.clone();
        late_entry(backend->battle_entry_rect).setTo(cv::Scalar::all(12));

        struct Case
        {
            std::string_view name;
            cv::Mat first;
            Fault fault;
            bool selects;
            bool enters;
            bool success;
            int options;
            cv::Mat intro;
            cv::Mat transition;
            int intro_count = 3;
            bool authentication = false;
        };

        const Case cases[] {
            { "original", battle, Fault::None, false, true, true, 0 },
            { "missing-title", missing_title, Fault::None, false, false, false, 0 },
            { "one-row", choice, Fault::None, true, true, true, 1 },
            { "title-without-entry", title_only, Fault::None, true, true, true, 1 },
            { "transition-after-option", choice, Fault::ChangedPage, false, true, true, 1 },
            { "entry-before-title", battle, Fault::None, false, true, true, 0, missing_title },
            { "title-before-entry", battle, Fault::None, false, true, true, 0, late_entry },
            { "auth-after-option", choice, Fault::ChangedPage, false, false, false, 1, {}, auth, 0, true },
            { "auth-before-input", auth, Fault::None, false, false, false, 0, choice, {}, 1, true },
        };
        int failures = 0;
        for (const auto& scenario : cases) {
            const auto next = scenario.enters ? trigger_task->next : asst::TaskList { followup };
            if (!task.override_next(trigger, next) || !task.override_next(combat->name, {}) ||
                !task.override_next(emergency->name, {})) {
                return 2;
            }
            backend->reset({ scenario.selects ? 0 : 2, 0, scenario.fault });
            backend->page = scenario.first;
            backend->other_page = scenario.transition.empty() ? battle : scenario.transition;
            backend->intro_page = scenario.intro;
            backend->intro_frames = scenario.intro.empty() ? 0 : scenario.intro_count;
            backend->after_confirmation = scenario.selects ? battle : cv::Mat {};
            backend->pressed = scenario.first.clone();
            button.copyTo(backend->pressed(backend->confirmation_rect));
            process_errors = 0;
            auth_errors = 0;
            const bool result = task.run();
            const bool passed = result == scenario.success && backend->options == scenario.options &&
                                backend->confirms == int(scenario.selects) && backend->followups == 0 &&
                                backend->battle_enters == int(scenario.enters) && backend->unexpected == 0 &&
                                process_errors == int(!scenario.success) && auth_errors == int(scenario.authentication);
            std::cout << "Selection Self Binding " << scenario.name << " options=" << backend->options
                      << " confirms=" << backend->confirms << " entries=" << backend->battle_enters
                      << " followups=" << backend->followups << " errors=" << process_errors << " auth=" << auth_errors
                      << " pass=" << passed << std::endl;
            failures += !passed;
        }
        return failures != 0;
    }
    if (argc == 8 || argc == 9) {
        const bool liberation = argc == 9 && std::string_view(argv[8]) == "liberation";
        const bool camp = argc == 9 && std::string_view(argv[8]) == "camp";
        const bool duck_lead = argc == 9 && std::string_view(argv[8]) == "duck-lead";
        const bool recover_detail = camp || duck_lead;
        const std::string_view event_name = camp ? "扎营" : duck_lead ? "鸭爵主演？" : liberation ? "解脱" : "赴宴";
        auto choice_page = cv::imread(argv[6]);
        const auto detail_page = cv::imread(argv[7]);
        const auto expected =
            asst::Task.get(camp ? "Phantom@Roguelike@OptionChoose1-1" : "Phantom@Roguelike@OptionChoose2-2");
        if (theme != "Phantom" || !expected || choice_page.size() != cv::Size(1280, 720) ||
            detail_page.size() != cv::Size(1280, 720)) {
            return 2;
        }
        if (recover_detail) {
            auto& templates = asst::TemplResource::get_instance();
            const auto header = templates.get_templ("Phantom@Roguelike@StageEncounterOptionUnknown.png");
            const auto reward = templates.get_templ("Phantom@Roguelike@StageEncounterFixedLayoutReward.png");
            if (header.empty() || reward.empty()) {
                return 2;
            }
            // Keep the OCR title from the capture and restore the occluded row with the KR markers.
            choice_page(cv::Rect(400, 180, 560, 310)).setTo(cv::Scalar::all(0));
            choice_page(cv::Rect(1100, 120, 180, 480)).setTo(cv::Scalar::all(0));
            if (camp) {
                header.copyTo(choice_page(cv::Rect(1102, 320, header.cols, header.rows)));
                reward.copyTo(choice_page(cv::Rect(1168, 343, reward.cols, reward.rows)));
            }
            else {
                const auto leave = templates.get_templ("Phantom@Roguelike@StageEncounterOptionLeave.png");
                if (leave.empty()) {
                    return 2;
                }
                const auto first_row = asst::Task.get("Phantom@Roguelike@OptionChoose2-1")->specific_rect;
                const auto last_row = expected->specific_rect;
                header.copyTo(choice_page(cv::Rect(1102, first_row.y - 15, header.cols, header.rows)));
                header.copyTo(choice_page(cv::Rect(1102, last_row.y - 15, header.cols, header.rows)));
                leave.copyTo(choice_page(
                    cv::Rect(1170, last_row.y + (last_row.height - leave.rows) / 2, leave.cols, leave.rows)));
                // The failing attempt began before the HUD appeared.
                choice_page(cv::Rect(70, 0, 250, 70)).setTo(cv::Scalar::all(0));
            }
            backend->count_blocked_options = true;
        }
        plugin->use_initial_ocr = true;
        backend->page = choice_page;
        const auto rect = expected->specific_rect;
        backend->option_rect = { rect.x, rect.y, rect.width, rect.height };
        if (argc == 9 && !liberation && !recover_detail) {
            const auto intro = cv::imread(argv[8]);
            const auto close_event = cv::imread(
                std::string(argv[2]) + "/resource/template/Roguelike/Phantom/Phantom@Roguelike@CloseEvent.png");
            if (intro.size() != cv::Size(1280, 720) || close_event.empty()) {
                return 2;
            }
            backend->pressed = choice_page.clone();
            backend->confirmation_rect.y = rect.y + (rect.height - button.rows) / 2;
            button.copyTo(backend->pressed(backend->confirmation_rect));

            struct IntroScenario
            {
                std::string_view name;
                int frames;
                bool has_popup;
                bool has_result;
                bool selects;
                int observed_frames;
                bool has_partial_row = false;
            };

            const IntroScenario cases[] {
                { "late-choices", 8, true, false, true, 8 },
                { "intro-expired", 30, true, false, false, 23 },
                { "intro-without-close", 8, false, false, false, 7 },
                { "result-after-close", 8, true, true, false, 5 },
                { "partial-row-after-close", 8, true, false, false, 5, true },
            };
            int failures = 0;
            for (const auto& scenario : cases) {
                backend->reset({ 0, 0 });
                backend->collection_detail = scenario.has_popup ? detail_page : cv::Mat {};
                backend->intro_page = intro.clone();
                if (scenario.has_result) {
                    close_event.copyTo(backend->intro_page(cv::Rect(617, 635, close_event.cols, close_event.rows)));
                }
                if (scenario.has_partial_row) {
                    const cv::Rect upper_header(1100, 212, 180, 48);
                    choice_page(upper_header).copyTo(backend->intro_page(upper_header));
                }
                backend->intro_frames = scenario.frames;
                process_errors = 0;
                recognized_event.clear();
                const bool result = task.run();
                const int observed = scenario.frames - backend->intro_frames;
                const bool passed =
                    result == scenario.selects && backend->collection_closes == int(scenario.has_popup) &&
                    backend->options == int(scenario.selects) && backend->confirms == int(scenario.selects) &&
                    backend->followups == int(scenario.selects) && backend->unexpected == 0 &&
                    process_errors == int(!scenario.selects) && recognized_event == "赴宴" &&
                    observed == scenario.observed_frames;
                std::cout << "Phantom Banquet intro " << scenario.name << " frames=" << observed
                          << " closes=" << backend->collection_closes << " options=" << backend->options
                          << " confirms=" << backend->confirms << " unexpected=" << backend->unexpected
                          << " pass=" << passed << std::endl;
                failures += !passed;
            }
            return failures != 0;
        }
        const cv::Rect close_rect(620, 450, 40, 40);
        auto unrelated = backend->other_page.clone();
        detail_page(close_rect).copyTo(unrelated(close_rect));
        auto partial = detail_page.clone();
        const cv::Rect upper_header(1100, 212, 180, 48);
        choice_page(upper_header).copyTo(partial(upper_header));
        auto without_title = choice_page.clone();
        without_title(cv::Rect(100, 455, 100, 70)).setTo(cv::Scalar::all(0));

        struct BanquetScenario
        {
            std::string_view name;
            cv::Mat detail;
            Fault fault;
            int closes;
            bool selects;
            bool show_title_first = false;
            bool option_only = false;
            bool unrelated_confirmation = false;
            bool single_row = false;
            bool pending_confirmation = false;
        };

        int failures = 0;
        const std::vector<BanquetScenario> cases {
            { "ready", {}, Fault::None, 0, true },
            { "detail-closed", detail_page, Fault::None, 1, true },
            { "detail-stuck", detail_page, Fault::CollectionDetailStuck, 1, false },
            { "rows-without-title", detail_page, Fault::CollectionDetailDifferentPage, 1, false },
            { "unrelated-close", unrelated, Fault::None, 0, false, true },
            { "partial-rows-with-close", partial, Fault::None, 0, false },
            { "detail-reopened-after-choice", detail_page, Fault::CollectionDetailReopened, 1, false, false, true },
            { "confirm-outside-choice", {}, Fault::None, 0, false, false, true, true },
            { "confirm-outside-choice-after-detail", detail_page, Fault::None, 1, false, false, true, true },
            { .name = "detail-closed-one-row",
              .detail = detail_page,
              .fault = Fault::None,
              .closes = 1,
              .selects = true,
              .single_row = true },
        };
        const std::vector<BanquetScenario> detail_cases {
            { "ready", {}, Fault::None, 0, true },
            { "detail-closed", detail_page, Fault::None, 1, true },
            { "detail-after-option", detail_page, Fault::CollectionDetailAfterOption, 1, true },
            { .name = "confirmation-after-close",
              .detail = detail_page,
              .fault = Fault::CollectionDetailAfterOption,
              .closes = 1,
              .selects = true,
              .pending_confirmation = true },
            { "detail-stuck", detail_page, Fault::CollectionDetailStuck, 1, false },
            { "rows-without-title", detail_page, Fault::CollectionDetailDifferentPage, 1, false },
            { "unrelated-close", unrelated, Fault::None, 0, false, true },
            { "detail-reopened-after-choice", detail_page, Fault::CollectionDetailReopened, 1, false, false, true },
            { "confirm-outside-choice-after-detail", detail_page, Fault::None, 1, false, false, true, true },
            { "auth-before-close", detail_page, Fault::CollectionDetailAuthOnClose, 0, false },
            { "intro-before-detail", detail_page, Fault::CollectionDetailAfterIntro, 1, true },
        };
        for (const auto& scenario : recover_detail ? detail_cases : cases) {
            if ((liberation && scenario.unrelated_confirmation && scenario.detail.empty()) ||
                (!liberation && scenario.single_row) ||
                (!duck_lead && scenario.fault == Fault::CollectionDetailAfterIntro)) {
                continue;
            }
            const auto target = scenario.single_row ? asst::Task.get("Phantom@Roguelike@OptionChoose1-1") : expected;
            const auto row = target->specific_rect;
            backend->option_rect = { row.x, row.y, row.width, row.height };
            backend->page = choice_page;
            if (scenario.single_row) {
                const auto base =
                    std::string(argv[3]) + "/resource/template/Roguelike/Phantom/Phantom@Roguelike@StageEncounter";
                const auto header = cv::imread(base + "OptionUnknown.png");
                const auto reward = cv::imread(base + "FixedLayoutReward.png");
                if (header.empty() || reward.empty()) {
                    return 2;
                }
                backend->page = choice_page.clone();
                backend->page(cv::Rect(1100, 120, 180, 480)).setTo(cv::Scalar::all(0));
                header.copyTo(backend->page(cv::Rect(1102, 320, header.cols, header.rows)));
                reward.copyTo(backend->page(cv::Rect(1168, 343, reward.cols, reward.rows)));
            }
            const bool needs_retry =
                scenario.fault == Fault::CollectionDetailAfterOption && !scenario.pending_confirmation;
            backend->reset({ int(needs_retry), 0, scenario.fault });
            backend->collection_detail = scenario.detail;
            backend->first_capture = scenario.show_title_first ? choice_page : cv::Mat {};
            backend->other_page = without_title;
            backend->intro_frames = 0;
            if (scenario.fault == Fault::CollectionDetailAfterIntro) {
                backend->intro_page = detail_page.clone();
                backend->intro_page(close_rect).setTo(cv::Scalar::all(0));
                backend->intro_frames = 3;
            }
            const int confirmation_y = camp ? 283 : duck_lead ? 355 : row.y + (row.height - button.rows) / 2;
            backend->confirmation_rect.y = scenario.unrelated_confirmation ? (duck_lead ? 210 : 190) : confirmation_y;
            backend->pressed = backend->page.clone();
            if (scenario.pending_confirmation) {
                backend->pressed(cv::Rect(1100, 120, 180, 480)).setTo(cv::Scalar::all(0));
            }
            button.copyTo(backend->pressed(backend->confirmation_rect));
            const bool authentication = scenario.fault == Fault::CollectionDetailAuthOnClose;
            task.set_terminal_screen(authentication ? "RoguelikeAuthenticationFailed" : "");
            if (authentication) {
                const auto auth = asst::TemplResource::get_instance().get_templ("RoguelikeAuthenticationFailed.png");
                if (auth.empty()) {
                    return 2;
                }
                backend->other_page = cv::Mat::zeros(detail_page.size(), detail_page.type());
                auth.copyTo(backend->other_page(cv::Rect(390, 310, auth.cols, auth.rows)));
            }
            process_errors = 0;
            auth_errors = 0;
            recognized_event.clear();
            const bool result = task.run();
            const bool passed = result == scenario.selects && backend->collection_closes == scenario.closes &&
                                backend->options == int(scenario.selects || scenario.option_only) + int(needs_retry) &&
                                backend->confirms == int(scenario.selects) &&
                                backend->followups == int(scenario.selects) && backend->unexpected == 0 &&
                                process_errors == int(!scenario.selects) && auth_errors == int(authentication) &&
                                recognized_event == event_name;
            std::cout << (camp         ? "Selection Camping "
                          : duck_lead  ? "Selection Duck Lead "
                          : liberation ? "Selection Liberation "
                                       : "Phantom Banquet ")
                      << scenario.name << " closes=" << backend->collection_closes << " options=" << backend->options
                      << " confirms=" << backend->confirms << " unexpected=" << backend->unexpected
                      << " pass=" << passed << std::endl;
            failures += !passed;
        }
        return failures != 0;
    }
    // External captures exercise the real selection policy and layout against a simulated confirmation.
    if (argc >= 10) {
        const bool force_blocked_row = argc == 11 && std::string_view(argv[10]) == "blocked";
        const bool casket_replay = argc == 11 && std::string_view(argv[10]) == "casket";
        if (argc == 11 && !force_blocked_row && !casket_replay) {
            return 2;
        }
        backend->page = cv::imread(argv[6]);
        const auto expected = asst::Task.get(theme + "@Roguelike@OptionChoose" + argv[8] + "-" + argv[9]);
        if (!expected || backend->page.size() != cv::Size(1280, 720)) {
            return 2;
        }
        plugin->event = argv[7];
        if (force_blocked_row) {
            auto& event = asst::RoguelikeStageEncounter.m_events.at({ theme, -1 }).at(plugin->event);
            event.choice_require.clear();
            event.default_choose = std::stoul(argv[9]);
        }
        const auto rect = expected->specific_rect;
        backend->option_rect = { rect.x, rect.y, rect.width, rect.height };
        if (theme == "Phantom" && plugin->event == "鼠胆神偷") {
            plugin->use_initial_ocr = !force_blocked_row;
            backend->confirmation_rect.y = std::string_view(argv[9]) == "3" ? 428 : 138;
        }
        if (theme == "Phantom" && !force_blocked_row &&
            (plugin->event == "锡人" || plugin->event == "迷幻烛火" || plugin->event == "哥伦比亚酒商" ||
             plugin->event == "剧目需求")) {
            plugin->use_initial_ocr = true;
        }
        if (casket_replay) {
            if (theme != "Phantom" || plugin->event != "邪恶之棺" || std::string_view(argv[8]) != "2" ||
                std::string_view(argv[9]) != "2") {
                return 2;
            }
            plugin->use_initial_ocr = true;
            const auto upper = asst::Task.get("Phantom@Roguelike@OptionChoose2-1")->specific_rect;
            const cv::Rect upper_click(upper.x, upper.y, upper.width, upper.height);
            const cv::Rect lower_click(rect.x, rect.y, rect.width, rect.height);
            const auto raw = backend->page.clone();

            struct CasketScenario
            {
                std::string_view name;
                int options;
                bool succeeds;
                bool active = false;
                bool missing_reward = false;
                bool wrong_confirmation = false;
                bool becomes_active = false;
                bool use_title_frame = false;
            };

            const CasketScenario scenarios[] {
                { "disabled", 1, true },
                { "retry", 2, true },
                { "active-with-cost", 1, true, true },
                { "no-reward", 0, false, false, true },
                { "wrong-confirmation", 1, false, false, false, true },
                { "changed-choice", 1, false, false, false, false, true },
                { .name = "title-frame", .options = 1, .succeeds = true, .use_title_frame = true },
            };
            int failures = 0;
            for (const auto& scenario : scenarios) {
                const bool first = scenario.active;
                backend->option_rect = first ? upper_click : lower_click;
                backend->disabled_option_rect = first ? cv::Rect {} : upper_click;
                backend->page = raw.clone();
                const cv::Rect upper_header(1102, 247, 100, 12);
                const cv::Rect lower_header(1102, 392, 100, 12);
                if (first) {
                    raw(lower_header).copyTo(backend->page(upper_header));
                }
                if (scenario.missing_reward) {
                    backend->page(cv::Rect(1141, 405, 104, 85)).setTo(cv::Scalar::all(0));
                }
                backend->other_page = backend->page.clone();
                raw(lower_header).copyTo(backend->other_page(upper_header));
                backend->confirmation_rect.y =
                    (first || scenario.wrong_confirmation ? upper.y : rect.y) + (rect.height - button.rows) / 2;
                backend->pressed = backend->page.clone();
                button.copyTo(backend->pressed(backend->confirmation_rect));
                if (scenario.use_title_frame) {
                    backend->first_capture = backend->page.clone();
                    raw(lower_header).copyTo(backend->page(upper_header));
                }
                backend->reset(
                    { int(scenario.options == 2), 0, scenario.becomes_active ? Fault::ChangedPage : Fault::None });
                process_errors = 0;
                recognized_event.clear();
                const bool result = task.run();
                const bool passed =
                    result == scenario.succeeds && backend->options == scenario.options &&
                    backend->confirms == int(scenario.succeeds) && backend->followups == int(scenario.succeeds) &&
                    backend->disabled_options == 0 && backend->unexpected == 0 &&
                    process_errors == int(!scenario.succeeds) &&
                    (scenario.missing_reward ? recognized_event.empty() : recognized_event == plugin->event);
                std::cout << "Selection Casket " << scenario.name << " options=" << backend->options
                          << " confirms=" << backend->confirms << " disabled=" << backend->disabled_options
                          << " unexpected=" << backend->unexpected << " pass=" << passed << std::endl;
                failures += !passed;
            }
            return failures != 0;
        }
        backend->pressed = backend->page.clone();
        button.copyTo(backend->pressed(backend->confirmation_rect));
        backend->reset({ 0, 0 });
        const bool result = task.run();
        std::cout << "Selection capture " << plugin->event << " rows=" << argv[8] << " choice=" << argv[9]
                  << " result=" << result << " options=" << backend->options << " confirms=" << backend->confirms
                  << " unexpected=" << backend->unexpected << std::endl;
        const int clicks = force_blocked_row ? 0 : 1;
        const bool passed = result == !force_blocked_row && backend->options == clicks && backend->confirms == clicks &&
                            backend->followups == clicks && backend->unexpected == 0 &&
                            process_errors == int(force_blocked_row) &&
                            (!plugin->use_initial_ocr || recognized_event == plugin->event);
        return passed ? 0 : 1;
    }
    int failures = 0;
    if (theme == "Mizuki") {
        plugin->event = "为了生存";
        const auto original_rect = backend->option_rect;
        // The recorded opening only accepts the centered row, even though a later page has two choices.
        backend->option_rect = cv::Rect(1175, 335, 100, 60);
        backend->reset({ 0, 0 });
        const bool result = task.run();
        const bool passed = result && backend->options == 1 && backend->confirms == 1 && backend->followups == 1 &&
                            backend->unexpected == 0 && process_errors == 0;
        std::cout << "Mizuki For Survival opening: single centered option pass=" << passed << std::endl;
        failures += !passed;
        backend->option_rect = original_rect;
        plugin->event = fixed_events.at(theme);
    }
    if (theme == asst::RoguelikeTheme::Sami) {
        const auto& event = asst::RoguelikeStageEncounter.get_events(theme, config->get_mode()).at("随到随取");
        const auto at_threshold = SelectionPlugin::process_task(event, 3);
        const auto above_threshold = SelectionPlugin::process_task(event, 4);
        std::cout << "Finders keepers: vision 3 selects " << at_threshold << ", vision 4 selects " << above_threshold
                  << std::endl;
        failures += at_threshold != 1 || above_threshold != 2;
    }
    std::vector<Scenario> cases { { 0, 0 },
                                  { 1, 0 },
                                  { 0, 1 },
                                  { 99, 0 },
                                  { 0, 99 },
                                  { 0, 0, Fault::ChangedPage },
                                  { 0, 0, Fault::CaptureFailed },
                                  { 0, 0, Fault::OptionFailed },
                                  { 0, 0, Fault::ConfirmationFailed },
                                  { 1, 0, Fault::None, 2 } };
    if (fixed) {
        cases.push_back({ 0, 0, Fault::DirectTransition });
    }
    if (!fixed) {
        cases.push_back({ 0, 0, Fault::NoAnchors });
    }
    if (theme == "BlackFlow") {
        cases.push_back({ 99, 0, Fault::None, 1, true });
    }
    for (const Scenario scenario : cases) {
        if (scenario.blackflow_route) {
            const auto marker = cv::imread(
                std::string(argv[2]) +
                "/resource/template/Roguelike/BlackFlow/"
                "BlackFlow@RoguelikeEncounterOptionAnalyzer-OptionHeaderBar-40.png");
            if (marker.empty()) {
                return 2;
            }
            marker.copyTo(backend->page(cv::Rect(835, 288, marker.cols, marker.rows)));
            auto session = std::make_shared<asst::blackflow::BlackFlowSession>();
            session->m_policy.emplace();
            session->m_page_context.emplace().stage = asst::blackflow::PageExecutionStage::Running;
            session->m_transaction.emplace().m_stage = asst::blackflow::MoveTransactionStage::Committed;
            plugin->event = "未涉足之树";
            plugin->set_blackflow_session(session);
        }
        backend->reset(scenario);
        plugin->pages = scenario.pages;
        process_errors = 0;
        const bool success = (scenario.fault == Fault::None || scenario.fault == Fault::DirectTransition) &&
                             scenario.missed_options < 2 && scenario.missed_confirmations < 2;
        bool result = false;
        try {
            result = task.run();
        }
        catch (const UnexpectedInput&) {
            // Bound unpatched retries so the negative control can finish.
        }
        const int confirms = (scenario.fault != Fault::None && scenario.fault != Fault::ConfirmationFailed) ||
                                     scenario.missed_options >= 2
                                 ? 0
                                 : std::min(2, scenario.missed_confirmations + 1);
        const bool route_preserved = !scenario.blackflow_route ||
                                     asst::Task.m_json_all_tasks_info.at("BlackFlow@Roguelike@StageEncounterResult")
                                             .get("baseTask", std::string()) == "BlackFlow@Roguelike@RecoveryFailed";
        const int options =
            scenario.fault == Fault::NoAnchors ? 0 : scenario.pages * std::min(2, scenario.missed_options + 1);
        const bool passed = route_preserved && result == success && backend->options == options &&
                            backend->confirms == scenario.pages * confirms && backend->followups == int(success) &&
                            backend->unexpected == 0 && process_errors == int(!success) &&
                            backend->saw_failed_reconnect == (scenario.fault == Fault::CaptureFailed);
        std::cout << "Selection " << theme << " missedOptions=" << scenario.missed_options
                  << " missedConfirms=" << scenario.missed_confirmations
                  << " fault=" << static_cast<int>(scenario.fault) << " pages=" << scenario.pages
                  << " result=" << result << " options=" << backend->options << " confirms=" << backend->confirms
                  << " followups=" << backend->followups << " unexpected=" << backend->unexpected
                  << " processErrors=" << process_errors << " routePreserved=" << route_preserved << " pass=" << passed
                  << std::endl;
        failures += !passed;
    }
    if (theme == "Phantom" || theme == "Sami") {
        plugin->event = theme == "Phantom" ? "解脱" : "探寻前路";
        const int standard_rows = theme == "Phantom" ? 2 : 3;
        const auto path = std::string(argv[2]) + "/resource/template/Roguelike/" + theme + "/" + theme +
                          "@Roguelike@StageEncounterOptionLeave.png";
        const auto marker = cv::imread(path);
        if (marker.empty()) {
            return 2;
        }
        for (const auto [rows, visible] : std::vector<std::pair<int, int>> { { standard_rows, standard_rows },
                                                                             { standard_rows - 1, standard_rows - 1 },
                                                                             { standard_rows, 1 },
                                                                             { standard_rows, 0 } }) {
            backend->reset({ 0, 0 });
            plugin->pages = 1;
            backend->set_layout(theme, rows, std::min(rows, 2), visible, marker, button);
            process_errors = 0;
            const bool success = rows == visible;
            const bool result = task.run();
            const bool passed = result == success && backend->options == int(success) &&
                                backend->confirms == int(success) && backend->followups == int(success) &&
                                backend->unexpected == 0 && process_errors == int(!success);
            std::cout << "Selection layout " << theme << " rows=" << rows << " visible=" << visible
                      << " result=" << result << " options=" << backend->options << " confirms=" << backend->confirms
                      << " unexpected=" << backend->unexpected << " pass=" << passed << std::endl;
            failures += !passed;
        }
    }
    if (theme == "Phantom" && std::filesystem::path(argv[3]).filename() == "YoStarKR") {
        const auto base = std::string(argv[3]) + "/resource/template/Roguelike/Phantom/Phantom@Roguelike@StageEncounter";
        const auto header = cv::imread(base + "OptionUnknown.png");
        const auto reward = cv::imread(base + "FixedLayoutReward.png");
        if (header.empty() || reward.empty()) {
            return 2;
        }
        for (const bool active : { false, true }) {
            backend->reset({ 0, 0 });
            backend->set_layout(theme, 1, 1, 0, {}, button);
            header.copyTo(backend->page(cv::Rect(1102, 320, header.cols, header.rows)));
            if (active) {
                reward.copyTo(backend->page(cv::Rect(1168, 343, reward.cols, reward.rows)));
            }
            backend->pressed = backend->page.clone();
            button.copyTo(backend->pressed(backend->confirmation_rect));
            process_errors = 0;
            const bool result = task.run();
            const bool passed = result == active && backend->options == int(active) &&
                                backend->confirms == int(active) && backend->followups == int(active) &&
                                backend->unexpected == 0 && process_errors == int(!active);
            std::cout << "Phantom KR single row active=" << active << " pass=" << passed << std::endl;
            failures += !passed;
        }

        const auto leave = cv::imread(
            std::string(argv[2]) +
            "/resource/template/Roguelike/Phantom/Phantom@Roguelike@StageEncounterOptionLeave.png");
        if (leave.empty()) {
            return 2;
        }
        cv::Mat dimmed_header;
        header.convertTo(dimmed_header, -1, 0.33);

        struct CostScenario
        {
            bool upper_enabled, lower_enabled, red_cost, has_leave;
            int choice, missed_options;
            int rows = 2;
            bool middle_visible = true;
            int leave_y = 0;
            bool wrong_confirmation = false;
            Fault fault = Fault::None;
            std::string_view two_row_event = "锡人";
        };

        constexpr std::string_view UnlistedCostEvent = "Unlisted two-row cost";
        auto& events = asst::RoguelikeStageEncounter.m_events.at({ theme, -1 });
        auto unlisted_cost = events.at("剧目需求");
        unlisted_cost.name = UnlistedCostEvent;
        events.emplace(std::string(UnlistedCostEvent), std::move(unlisted_cost));

        const std::vector<CostScenario> scenarios {
            { true, true, false, true, 1, 0 },
            { false, true, true, true, 2, 0 },
            { false, true, true, true, 2, 1 },
            { false, true, true, false, 0, 0 },
            { false, false, true, true, 0, 0 },
            { true, true, true, true, 1, 0 },
            { true, true, true, true, 1, 1 },
            { true, true, true, true, 1, 0, 2, true, 0, false, Fault::ChangedPage },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 1,
              .missed_options = 1,
              .two_row_event = "迷幻烛火" },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 1,
              .missed_options = 0,
              .fault = Fault::ChangedPage,
              .two_row_event = "迷幻烛火" },
            { .upper_enabled = false,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = false,
              .choice = 0,
              .missed_options = 0,
              .two_row_event = "迷幻烛火" },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 1,
              .missed_options = 1,
              .two_row_event = "哥伦比亚酒商" },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 1,
              .missed_options = 0,
              .fault = Fault::ChangedPage,
              .two_row_event = "哥伦比亚酒商" },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 1,
              .missed_options = 1,
              .two_row_event = "剧目需求" },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 1,
              .missed_options = 0,
              .fault = Fault::ChangedPage,
              .two_row_event = "剧目需求" },
            { .upper_enabled = true,
              .lower_enabled = true,
              .red_cost = true,
              .has_leave = true,
              .choice = 0,
              .missed_options = 0,
              .two_row_event = UnlistedCostEvent },
            { false, true, false, true, 0, 0 },
            { true, true, true, true, 1, 0, 3 },
            { false, true, true, true, 3, 0, 3 },
            { false, true, true, true, 3, 1, 3 },
            { false, true, true, false, 0, 0, 3 },
            { false, false, true, true, 0, 0, 3 },
            { false, true, false, true, 0, 0, 3 },
            { false, true, true, true, 0, 0, 3, false },
            { false, true, true, true, 0, 0, 3, true, 333 },
            { false, true, true, true, 0, 0, 3, true, 465 },
            { false, true, true, true, 3, 0, 3, true, 0, true },
            { false, true, true, true, 3, 0, 3, true, 0, false, Fault::DirectTransition },
        };
        for (const auto scenario : scenarios) {
            const bool three_rows = scenario.rows == 3;
            plugin->event = three_rows ? "鼠胆神偷" : scenario.two_row_event;
            backend->reset({ scenario.missed_options, 0, scenario.fault });
            backend->set_layout(theme, scenario.rows, std::max(1, scenario.choice), 0, {}, button);
            (scenario.upper_enabled ? header : dimmed_header)
                .copyTo(backend->page(cv::Rect(1102, three_rows ? 175 : 247, header.cols, header.rows)));
            if (three_rows && scenario.middle_visible) {
                header.copyTo(backend->page(cv::Rect(1102, 320, header.cols, header.rows)));
                cv::putText(backend->page, "1", { 990, 380 }, cv::FONT_HERSHEY_SIMPLEX, 0.8, { 20, 20, 180 }, 2);
            }
            (scenario.lower_enabled ? header : dimmed_header)
                .copyTo(backend->page(cv::Rect(1102, three_rows ? 465 : 392, header.cols, header.rows)));
            if (scenario.red_cost) {
                cv::putText(
                    backend->page,
                    "2",
                    { 990, three_rows ? 234 : 306 },
                    cv::FONT_HERSHEY_SIMPLEX,
                    0.8,
                    { 20, 20, 180 },
                    2);
            }
            if (scenario.has_leave) {
                const int default_leave_y = three_rows ? 478 : 405;
                const int y = scenario.leave_y > 0 ? scenario.leave_y : default_leave_y;
                leave.copyTo(backend->page(cv::Rect(1150, y, leave.cols, leave.rows)));
            }
            backend->confirmation_rect.y = 190;
            if (three_rows) {
                backend->confirmation_rect.y = scenario.choice == 3 ? 428 : 138;
            }
            if (scenario.wrong_confirmation) {
                backend->confirmation_rect.y = 283;
            }
            const auto other_page = backend->other_page;
            if (scenario.fault == Fault::ChangedPage) {
                backend->other_page = backend->page.clone();
                dimmed_header.copyTo(backend->other_page(cv::Rect(1102, 247, header.cols, header.rows)));
            }
            backend->pressed = backend->page.clone();
            button.copyTo(backend->pressed(backend->confirmation_rect));
            process_errors = 0;
            const bool result = task.run();
            backend->other_page = other_page;
            const bool selects = scenario.choice != 0;
            const bool expected = selects && !scenario.wrong_confirmation && scenario.fault == Fault::None;
            const bool passed = result == expected && backend->options == int(selects) + scenario.missed_options &&
                                backend->confirms == int(expected) && backend->followups == int(expected) &&
                                backend->unexpected == 0 && process_errors == int(!expected);
            std::cout << "Phantom KR cost event=" << plugin->event << " rows=" << scenario.rows
                      << " choice=" << scenario.choice
                      << " retry=" << scenario.missed_options << " pass=" << passed << std::endl;
            failures += !passed;
        }
    }
    if (theme == "Sami") {
        plugin->event = "鲍勃杂货店";

        struct ShopLayout
        {
            int rows, choice, visible, first_visible, vision;
            bool leave, success;
        };

        const auto base =
            std::string(argv[2]) + "/resource/template/Roguelike/Sami/Sami@Roguelike@StageEncounterOption";
        const auto leave = cv::imread(base + "Leave.png"), relic = cv::imread(base + "Free.png");
        if (leave.empty() || relic.empty()) {
            return 2;
        }
        const bool header_enabled = !std::filesystem::equivalent(argv[2], argv[3]);
        if (header_enabled != asst::Task.is_explicit_task("Sami@Roguelike@StageEncounterFixedLayoutHeader")) {
            return 1;
        }
        for (const ShopLayout layout : std::vector<ShopLayout> { { 3, 1, 3, 1, 0, false, true },
                                                                 { 4, 4, 4, 1, 0, false, true },
                                                                 { 1, 1, 1, 1, 0, true, true },
                                                                 { 3, 2, 1, 2, 0, false, false },
                                                                 { 3, 2, 1, 2, 2, false, !header_enabled } }) {
            backend->reset({ 0, 0 });
            plugin->pages = 1;
            backend->set_layout(
                theme,
                layout.rows,
                layout.choice,
                layout.visible,
                layout.leave ? leave : relic,
                button,
                layout.first_visible,
                layout.vision);
            if (layout.vision == 2) {
                backend->option_rect &= cv::Rect(1175, 335, 100, 60);
            }
            process_errors = 0;
            const bool result = task.run();
            const bool passed = result == layout.success && backend->options == int(layout.success) &&
                                backend->confirms == int(layout.success) && backend->followups == int(layout.success) &&
                                backend->unexpected == 0 && process_errors == int(!layout.success);
            std::cout << "Selection shop rows=" << layout.rows << " visible=" << layout.visible
                      << " vision=" << layout.vision << " leave=" << layout.leave << " result=" << result
                      << " options=" << backend->options << " unexpected=" << backend->unexpected << " pass=" << passed
                      << std::endl;
            failures += !passed;
        }

        if (!header_enabled) {
            return failures ? 1 : 0;
        }
        const auto kr_templates =
            std::string(argv[3]) + "/resource/template/Roguelike/Sami/Sami@Roguelike@StageEncounterFixedLayout";
        const auto header = cv::imread(kr_templates + "Header.png"), reward = cv::imread(kr_templates + "Reward.png");
        if (header.empty() || reward.empty()) {
            return 2;
        }

        struct HeaderLayout
        {
            std::vector<int> headers;
            bool reward_visible, success;
            bool hide_header_after_click = false;
            int missed_clicks = 0;
        };

        for (const HeaderLayout& layout : std::vector<HeaderLayout> { { { 137, 302, 467 }, true, true },
                                                                      { { 137, 302, 467 }, false, false },
                                                                      { { 137, 467 }, true, false },
                                                                      { { 302 }, true, false },
                                                                      { { 137, 302, 467, 580 }, true, false },
                                                                      { { 137, 302, 467 }, true, true, false, 1 },
                                                                      { { 137, 302, 467 }, true, false, true } }) {
            backend->reset({ layout.missed_clicks, 0 });
            backend->set_layout(theme, 3, 1, 0, relic, button);
            for (const int y : layout.headers) {
                header.copyTo(backend->page(cv::Rect(1240, y, header.cols, header.rows)));
            }
            if (layout.reward_visible) {
                reward.copyTo(backend->page(cv::Rect(902, 183, reward.cols, reward.rows)));
            }
            if (layout.hide_header_after_click) {
                backend->reset({ 0, 0, Fault::ChangedPage });
                backend->other_page = backend->page.clone();
                backend->other_page(cv::Rect(1240, 467, header.cols, header.rows)).setTo(0);
            }
            backend->pressed = backend->page.clone();
            button.copyTo(backend->pressed(backend->confirmation_rect));
            process_errors = 0;
            const bool result = task.run();
            const bool passed =
                result == layout.success &&
                backend->options == int(layout.success || layout.hide_header_after_click) + layout.missed_clicks &&
                backend->confirms == int(layout.success) && backend->followups == int(layout.success) &&
                backend->unexpected == 0 && process_errors == int(!layout.success);
            std::cout << "Selection headers=" << layout.headers.size() << " reward=" << layout.reward_visible
                      << " changedAfterClick=" << layout.hide_header_after_click << " options=" << backend->options
                      << " pass=" << passed << std::endl;
            failures += !passed;
        }
    }
    return failures ? 1 : 0;
}
