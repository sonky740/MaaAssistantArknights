#pragma once
#include "Task/InterfaceTask.h"
#include "Task/Reclamation/RA4SettlementStop.h"

namespace asst
{
class ProcessTask;
class ReclamationConfig;

class ReclamationTask : public InterfaceTask
{
public:
    inline static constexpr std::string_view TaskType = "Reclamation";

    ReclamationTask(const AsstCallback& callback, Assistant* inst);
    virtual ~ReclamationTask() override = default;

    virtual bool set_params(const json::value& params) override;

    bool run() override;
    bool request_settlement_stop();

    bool settlement_confirmed() const { return m_settlement_confirmed; }

    const RA4SettlementStop& settlement_stop() const { return m_settlement_stop; }

private:
    bool confirm_settlement();
    bool m_settlement_confirmed = false;
    std::atomic_bool m_ra4 = false;
    RA4SettlementStop m_settlement_stop;
    std::shared_ptr<ProcessTask> m_reclamation_task_ptr = nullptr;
    std::shared_ptr<ReclamationConfig> m_config_ptr = nullptr;
};
}
