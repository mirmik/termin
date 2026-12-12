#include <termin/robotics/servo_control.hpp>

#include <algorithm>
#include <array>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <vector>

using namespace termin;
using namespace termin::robotics;

namespace {
    ArticulationUnit3D rotor(std::size_t parent, double inertia) {
        return {.parent_unit = parent,
                .motion_twist_at_unit = {Vec3::unit_z(), Vec3::zero()},
                .inertia = {1.0, {inertia, inertia, inertia}, Pose3::identity()}};
    }

    bool sample(const Articulation3D& model, double input, double limit, double gain) {
        // Both coordinates are joint angles. The second is measured from rotor 1.
        constexpr double step = 0.005;
        const std::array<ServoChannel3D, 2> channels{{
            {0, input, 18.0, limit},
            {1, 0.0, gain, 10.0},
        }};
        std::vector<double> command;
        if (!predict_servo_efforts(model, Vec3::zero(), step, channels, command)) {
            std::cerr << "Prediction failed for input " << input << '\n';
            return false;
        }
        const double first = std::clamp(command[0], -limit, limit);
        const double second = std::clamp(command[1], -10.0, 10.0);
        std::cout << input << ',' << limit << ',' << gain << ',' << command[0] << ','
                  << first << ',' << command[1] << ',' << second << '\n';
        return true;
    }
} // namespace

int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--sweep")) {
        std::cerr << "Usage: coaxial [--sweep]\n";
        return 2;
    }
    const Articulation3D model({rotor(articulation_root_frame, 0.02), rotor(0, 0.01)},
                               {{0.0, 0.0}, {0.0, 0.0}});
    std::cout << std::setprecision(16)
              << "input_1,limit_1,gain_2,command_1,applied_1,command_2,applied_2\n";
    if (argc == 1) {
        return sample(model, 40.0, 1.5, 8.0) ? 0 : 1;
    }
    for (double gain : {8.0, 0.0}) {
        for (double limit : {0.5, 1.5, 5.0, 20.0}) {
            for (int tick = -400; tick <= 400; ++tick) {
                if (!sample(model, tick / 10.0, limit, gain)) {
                    return 1;
                }
            }
        }
    }
}
