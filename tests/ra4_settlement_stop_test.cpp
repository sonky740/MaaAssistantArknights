#include "Task/Reclamation/RA4SettlementStop.h"

#include <cstdlib>
#include <future>
#include <thread>

static void require(bool result)
{
    if (!result) {
        std::abort();
    }
}

int main()
{
    constexpr auto open = "RelaunchAnchor@RA@RA4-OpenConstruction";
    constexpr auto finish = "RelaunchAnchor@RA@RA4-FinishConstruction";
    const auto succeed = [] {
        return true;
    };
    const auto fail = [] {
        return false;
    };
    const auto forbidden = [] {
        require(false);
        return true;
    };
    asst::RA4SettlementStop before_open;
    before_open.request();
    require(!before_open.click(open, forbidden));

    asst::RA4SettlementStop in_flight;
    std::promise<void> input_started;
    std::promise<void> allow_return;
    std::thread sender([&] {
        require(in_flight.click(open, [&] {
            input_started.set_value();
            allow_return.get_future().wait();
            return true;
        }));
    });
    input_started.get_future().wait();
    auto request = std::async(std::launch::async, [&] { in_flight.request(); });
    allow_return.set_value();
    sender.join();
    request.get();
    require(!in_flight.halt_between_rounds());
    require(!in_flight.click(finish, fail));
    require(!in_flight.finish_sent());
    require(in_flight.click(finish, succeed));
    require(in_flight.finish_sent());
    require(in_flight.halt_between_rounds());
    require(!in_flight.click(open, forbidden));
    require(!in_flight.click(finish, forbidden));

    asst::RA4SettlementStop retreat;
    require(retreat.click("UnattendedRA4Open", succeed));
    retreat.request();
    require(!retreat.click("RelaunchAnchor@RA@RA4-Exit", forbidden));
    require(!retreat.click("UnattendedRA4Open", forbidden));

    asst::RA4SettlementStop late_request;
    require(late_request.click(open, succeed));
    require(late_request.click(finish, succeed));
    late_request.request();
    require(!late_request.click("RelaunchAnchor@RA@RA4-Prepare", forbidden));

    asst::RA4SettlementStop uninterrupted;
    require(uninterrupted.click(open, succeed));
    require(uninterrupted.click(finish, succeed));
    require(uninterrupted.click(open, succeed));
    require(!uninterrupted.finish_sent());
}
