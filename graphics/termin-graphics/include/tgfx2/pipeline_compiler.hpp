#pragma once

#include <memory>
#include <span>
#include <vector>

#include "tgfx2/descriptors.hpp"
#include "tgfx2/tgfx2_api.h"

namespace tgfx {

    // Optional device capability. Only the device owner submits and collects.
    // The backend snapshots the entire batch before returning. Dropping the
    // ticket cancels publication without joining a worker or touching the device.
    struct PipelineTicket final {};

    class TGFX2_TYPE_API IPipelineCompiler {
    public:
        static constexpr size_t batch_limit = 16;
        virtual ~IPipelineCompiler() = default;

        // Null means busy. Invalid inputs and compiler failures throw.
        virtual std::shared_ptr<PipelineTicket> start_pipelines(std::span<const PipelineDesc> batch) = 0;
        // Never waits for a driver call. On success transfers all handles, in order.
        virtual bool take_pipelines(const PipelineTicket& ticket, std::vector<PipelineHandle>& results) = 0;
    };

} // namespace tgfx
