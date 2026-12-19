#pragma once

#include <span>
#include <string>
#include <vector>

#include <termin/animation/tc_animation_handle.hpp>
#include <termin/skeleton/tc_skeleton_handle.hpp>

namespace termin::runtime::detail {

    struct RigResources {
        std::vector<animation::TcAnimationClip> clips;
        std::vector<TcSkeleton> skeletons;

        void load(const std::string& type, const std::string& uuid, const std::string& name,
                  std::span<const uint8_t> bytes);
    };

} // namespace termin::runtime::detail
