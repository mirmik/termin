#include <termin/robotics/robotics.hpp>

#include <cmath>
#include <cstdio>
#include <vector>

using namespace termin;
using namespace termin::robotics;

int main() {
    ArticulationUnit3D arm;
    arm.diagnostic_name = "Arm";
    arm.motion_twist_at_unit = Screw3{Vec3::unit_y(), Vec3::zero()};
    arm.inertia = SpatialInertia3{2.0, {0.1, 0.1, 0.1}, Pose3::translation(0.5, 0.0, 0.0)};
    Articulation3D model({arm}, {{0.0}, {3.0}}, "Lever");
    if (model.diagnostic() != Articulation3DDiagnostic::None) {
        std::fprintf(stderr, "Invalid lever: %s\n", articulation3d_diagnostic_name(model.diagnostic()).data());
        return 1;
    }

    const Vec3 gravity{0.0, 0.0, -10.0};
    Articulation3DWorkspace workspace;
    workspace.reserve(model.unit_count());
    std::vector<double> mass, steady, effort;
    const auto tip = model.point_kinematics(0, {1.0, 0.0, 0.0});
    if (!tip.ok() || !model.mass_matrix(mass, workspace) ||
        !model.inverse_dynamics(model.state().velocities, {0.0}, gravity, steady, workspace) ||
        !model.inverse_dynamics(model.state().velocities, {2.0}, gravity, effort, workspace)) {
        std::fprintf(stderr, "Cannot evaluate lever kinematics or inverse dynamics\n");
        return 2;
    }

    const auto velocity = tip.value.velocity_world;
    const auto bias = tip.value.bias_acceleration_world;
    std::printf("v_z = %.2f   bias_x = %.2f   energy = %.2f\n", velocity.z, bias.x, model.total_energy(gravity));
    std::printf("M = %.2f   torque(0) = %.2f   torque(2) = %.2f\n", mass[0], steady[0], effort[0]);
    if (std::abs(effort[0] - (steady[0] + 2.0 * mass[0])) > 1e-10) {
        std::fprintf(stderr, "Mass and inverse dynamics disagree\n");
        return 3;
    }
}
