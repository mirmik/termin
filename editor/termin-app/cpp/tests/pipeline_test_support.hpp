#pragma once

#include "guard_main.h"

#include <termin/render/tc_pipeline_template.hpp>

#include <string>

namespace termin::test {

    inline TcPipelineTemplate make_empty_pipeline_template(const std::string& name) {
        TcPipelineTemplate resource = TcPipelineTemplate::declare(name + "-uuid", name);
        tc_pipeline_template_payload_desc payload = {};
        payload.descriptor_version = TC_PIPELINE_TEMPLATE_DESCRIPTOR_VERSION;
        payload.execution_model = TC_PIPELINE_EXECUTION_SINGLE_VIEW;
        payload.name = name.c_str();
        REQUIRE(tc_pipeline_template_set_payload(resource.get(), &payload));
        return resource;
    }

} // namespace termin::test
