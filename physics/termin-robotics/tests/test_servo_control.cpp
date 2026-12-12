#include <termin/robotics/servo_control.hpp>

#include "test_check.hpp"

#include <array>
#include <cmath>
#include <limits>

using namespace termin;
using namespace termin::robotics;

namespace {
    ArticulationUnit3D rotor(std::size_t parent, double inertia) {
        return {.parent_unit = parent,
                .motion_twist_at_unit = {Vec3::unit_z(), Vec3::zero()},
                .inertia = {1.0, {inertia, inertia, inertia}, Pose3::identity()}};
    }

    void test_coupled_saturation() {
        // Coaxial rotors with M = [[.03, .01], [.01, .01]].
        const Articulation3D model({rotor(articulation_root_frame, 0.02), rotor(0, 0.01)},
                                   {{0.0, 0.0}, {0.0, 0.0}});
        constexpr double h = 0.005;
        constexpr double d1 = 0.5 * h * 18.0;
        constexpr double d2 = 0.5 * h * 8.0;
        std::vector<double> commands;
        for (const double sign : {-1.0, 1.0}) {
            std::array<ServoChannel3D, 2> channels{{{0, sign * 40.0, 18.0, 1.5}, {1, 0.0, 8.0, 10.0}}};
            TERMIN_ROBOTICS_CHECK(predict_servo_efforts(model, Vec3::zero(), h, channels, commands));
            const double a1 = sign * 1.5 / (0.03 - 0.01 * 0.01 / (0.01 + d2));
            const double a2 = -0.01 * a1 / (0.01 + d2);
            TERMIN_ROBOTICS_CHECK(std::abs(commands[0] - (channels[0].effort - d1 * a1)) < 1e-10);
            TERMIN_ROBOTICS_CHECK(std::abs(commands[1] + d2 * a2) < 1e-10);

            // Clipping a direct drive must induce exactly the same motion.
            channels[0].velocity_gain = 0.0;
            TERMIN_ROBOTICS_CHECK(predict_servo_efforts(model, Vec3::zero(), h, channels, commands));
            TERMIN_ROBOTICS_CHECK(commands[0] == channels[0].effort);
            TERMIN_ROBOTICS_CHECK(std::abs(commands[1] + d2 * a2) < 1e-10);
            channels[0].effort_limit = 0.0;
            TERMIN_ROBOTICS_CHECK(predict_servo_efforts(model, Vec3::zero(), h, channels, commands));
            TERMIN_ROBOTICS_CHECK(std::abs(commands[1]) < 1e-12);
        }
    }

    void test_floating_base_and_support() {
        const ArticulationFloatingBase3D base{.inertia = {1.0, {0.1, 0.1, 0.1}, Pose3::identity()}};
        const Articulation3D model(base, {rotor(articulation_root_frame, 0.02)}, {{0.0}, {0.0}});
        constexpr double h = 0.005;
        constexpr double d = 0.5 * h * 18.0;
        constexpr double response = 1.0 / 0.02 + 1.0 / 0.1;
        const Vec3 gravity{0.0, 0.0, -9.81};
        std::array<ServoChannel3D, 1> channels{{{6, 2.0, 18.0, 10.0}}};
        std::vector<double> commands;
        TERMIN_ROBOTICS_CHECK(predict_servo_efforts(model, gravity, h, channels, commands));
        TERMIN_ROBOTICS_CHECK(std::abs(commands[0] - 2.0 / (1.0 + d * response)) < 1e-12);

        // A balancing reaction keeps the observed acceleration zero. It must
        // not attenuate the static drive, even for a very low joint inertia.
        std::array<ServoObservation3D, 1> previous{{{2.0, 0.0}}};
        TERMIN_ROBOTICS_CHECK(predict_servo_efforts(model, gravity, h, channels, commands, previous));
        TERMIN_ROBOTICS_CHECK(std::abs(commands[0] - 2.0) < 1e-12);
        previous[0].acceleration = 3.0;
        channels[0].effort = 3.0;
        TERMIN_ROBOTICS_CHECK(predict_servo_efforts(model, gravity, h, channels, commands, previous));
        const double a = (3.0 + response * (3.0 - 2.0)) / (1.0 + d * response);
        TERMIN_ROBOTICS_CHECK(std::abs(commands[0] - (3.0 - d * a)) < 1e-12);

        previous[0].acceleration = std::numeric_limits<double>::quiet_NaN();
        TERMIN_ROBOTICS_CHECK(!predict_servo_efforts(model, gravity, h, channels, commands, previous));
        channels[0].dof_index = 0;
        TERMIN_ROBOTICS_CHECK(!predict_servo_efforts(model, gravity, h, channels, commands));
    }
} // namespace

int main() {
    test_coupled_saturation();
    test_floating_base_and_support();
}
