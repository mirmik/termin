#pragma once

#include <set>
#include <string>
#include <unordered_map>
#include <utility>

#include <render/tc_pipeline_template.h>
#include <tcbase/trent/trent.h>
#include <termin/runtime/runtime_package.hpp>

namespace termin::runtime::detail {

    // Immutable after package registration. Keep references, never pass instances
    // or material owners, so planning can run against the current scene catalog.
    class PackagePipelinePlan {
        using MaterialRefs = std::set<std::pair<std::string, std::string>>; // UUID or name
        std::unordered_map<std::string, MaterialRefs> materials_;
        std::unordered_map<std::string, std::string> uuid_by_name_;

    public:
        void index(const nos::trent& entry, const tc_pipeline_template& definition);
        void collect(tc_scene_handle scene, ResourceSet& additions) const;
    };

} // namespace termin::runtime::detail
