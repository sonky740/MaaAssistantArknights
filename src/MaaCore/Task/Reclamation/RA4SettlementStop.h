#pragma once

#include <atomic>
#include <mutex>
#include <string_view>

namespace asst
{
class RA4SettlementStop
{
public:
    void request()
    {
        std::lock_guard lock(m_click_mutex);
        m_requested = true;
    }

    bool requested() const { return m_requested; }

    bool finish_sent() const { return m_round == Round::FinishSent; }

    bool halt_between_rounds() const { return requested() && m_round != Round::Playing; }

    // A request that wins this lock prevents the next round's first click.
    template <typename Click>
    bool click(std::string_view task, Click&& send)
    {
        std::lock_guard lock(m_click_mutex);
        const bool opens = task == "RelaunchAnchor@RA@RA4-OpenConstruction" || task == "UnattendedRA4Open";
        if (requested() && (opens || m_round != Round::Playing || task == "RelaunchAnchor@RA@RA4-Exit" ||
                            task == "RelaunchAnchor@RA@RA4-ExitSettleNow")) {
            return false;
        }
        if (!send()) {
            return false;
        }
        if (opens) {
            m_round = Round::Playing;
        }
        else if (task == "RelaunchAnchor@RA@RA4-FinishConstruction") {
            m_round = Round::FinishSent;
        }
        return true;
    }

private:
    enum class Round
    {
        BeforeStart,
        Playing,
        FinishSent,
    };
    std::mutex m_click_mutex;
    std::atomic_bool m_requested = false;
    Round m_round = Round::BeforeStart;
};
}
