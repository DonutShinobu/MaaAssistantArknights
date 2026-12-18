#pragma once

#include "Task/InterfaceTask.h"

namespace asst
{
class WorkshopRestockTask final : public InterfaceTask
{
public:
    inline static constexpr std::string_view TaskType = "WorkshopRestock";

    WorkshopRestockTask(const AsstCallback& callback, Assistant* inst) :
        InterfaceTask(callback, inst, TaskType)
    {
    }

    bool set_params(const json::value& params) override;
};
}
