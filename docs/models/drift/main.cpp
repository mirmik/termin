#include <termin/physics_qopt/physics_qopt.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <memory>
#include <utility>

using namespace termin;
using namespace termin::physics_qopt;

bool observe(ContactStepScheme scheme, int steps) {
    DynamicsSystem system;
    auto mass = std::make_unique<RigidBody3DContribution>(
        SpatialInertia3{1.0, {1, 1, 1}, Pose3::identity()}, RigidBody3DState{}, Vec3{0, 0, -10});
    auto force = std::make_unique<ForceOnBody3DContribution>(
        *mass, Screw3{Vec3::zero(), {1, 0, 0}});
    auto support = std::make_unique<ContactSet3DContribution>("floor");
    const auto* body = mass.get();
    const auto* contacts = support.get();
    Contact3D point{
        .key = 1,
        .endpoint_a = ContactEndpoint3D::static_world(Vec3::zero()),
        .endpoint_b = ContactEndpoint3D::rigid_body(*mass, Vec3::zero()),
        .normal_from_a_to_b_world = Vec3::unit_z(),
        .signed_gap = 0.0,
        .friction_coefficient = 0.5,
    };
    if (support->set_contacts({point}) != Contact3DDiagnostic::None ||
        system.add_contribution(std::move(mass)) != DynamicsSystemDiagnostic::None ||
        system.add_contribution(std::move(force)) != DynamicsSystemDiagnostic::None ||
        system.add_contribution(std::move(support)) != DynamicsSystemDiagnostic::None ||
        system.finalize() != DynamicsSystemDiagnostic::None) {
        std::cerr << "Cannot assemble model\n";
        return false;
    }

    DynamicsSystemStepOptions options;
    options.time_step = 1.0 / steps;
    options.contact_step_scheme = scheme;
    double max_speed = 0;
    for (int i = 0; i < steps; ++i) {
        const auto result = system.step(options);
        if (!result.ok()) {
            std::cerr << "Step " << i << ": " << dynamics_system_diagnostic_name(result.diagnostic)
                      << " / " << qopt::qp_status_name(result.status) << '\n';
            return false;
        }
        const auto& contact = contacts->states().at(0);
        max_speed = std::max(max_speed, contact.tangent_velocity_world.norm());
        if (contact.sliding || !contact.active) {
            std::cerr << "Lost sticking contact on step " << i << '\n';
            return false;
        }
    }

    const bool corrected = scheme == ContactStepScheme::CorrectedEndpoint;
    const double x = body->state().pose.lin.x;
    std::cout << (corrected ? "corrected" : "predicted") << "   " << steps
              << " steps   x = " << std::fixed << std::setprecision(3) << 1000 * x
              << " mm   max |v_t| = " << std::scientific << max_speed << " m/s\n";
    const double expected = corrected ? 0 : 0.5 * steps * options.time_step * options.time_step;
    return std::abs(x - expected) < 1e-9 && max_speed < 1e-9;
}

int main() {
    for (int steps : {100, 200, 1000}) {
        if (!observe(ContactStepScheme::CorrectedEndpoint, steps) ||
            !observe(ContactStepScheme::PredictedEndpoint, steps)) {
            return 1;
        }
    }
}
