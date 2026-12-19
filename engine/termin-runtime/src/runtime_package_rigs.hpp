#pragma once

#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <variant>
#include <vector>

#include <termin/animation/tc_animation_handle.hpp>
#include <termin/skeleton/tc_skeleton_handle.hpp>

namespace termin::runtime::detail {

    using PackageRig = std::variant<animation::TcAnimationClip, TcSkeleton>;

    // The returned publication owns the decoded data, never a live registry
    // handle. It can be discarded on the scene worker when a load is cancelled.
    using PackageRigPublication = std::function<PackageRig()>;
    PackageRigPublication prepare_package_rig(const std::string& type, const std::string& uuid,
                                              const std::string& name, std::span<const uint8_t> bytes,
                                              std::stop_token stop = {});

    struct RigResources {
        std::vector<PackageRig> handles;

        void load(const std::string& type, const std::string& uuid, const std::string& name,
                  std::span<const uint8_t> bytes);
    };

} // namespace termin::runtime::detail
