#pragma once

#include <span>

#include <termin/robotics/articulation3d.hpp>

namespace termin::robotics {

    struct ServoChannel3D {
        std::size_t dof_index;
        double effort; // Command evaluated at the current position and velocity.
        double velocity_gain; // Zero for a directly commanded motor.
        double effort_limit;
    };

    struct ServoObservation3D {
        double applied_effort;
        double acceleration; // Mean joint acceleration over the last completed step.
    };

    // Predict the common mid-step velocity under bounded drive loads. The
    // previous observations (one per channel) account for external reactions.
    // Without observations the initial prediction uses free dynamics.
    // The returned commands are pre-limit so the motor can report saturation.
    [[nodiscard]] TERMIN_ROBOTICS_API bool predict_servo_efforts(const Articulation3D& articulation,
                                                                  Vec3 gravity_world,
                                                                  double time_step,
                                                                  std::span<const ServoChannel3D> channels,
                                                                  std::vector<double>& commands,
                                                                  std::span<const ServoObservation3D> previous = {});
} // namespace termin::robotics
