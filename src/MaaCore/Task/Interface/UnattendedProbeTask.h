#pragma once

#include "Task/InterfaceTask.h"

namespace asst
{
class UnattendedProbeTask final : public InterfaceTask
{
public:
    inline static constexpr std::string_view TaskType = "UnattendedProbe";

    UnattendedProbeTask(const AsstCallback& callback, Assistant* inst) :
        InterfaceTask(callback, inst, TaskType)
    {
    }

    bool set_params(const json::value& params) override;
    bool run() override;

private:
    std::vector<std::string> m_candidates;
};
}
