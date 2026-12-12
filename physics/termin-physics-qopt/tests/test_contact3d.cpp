#include <termin/physics_qopt/contact3d.hpp>

#include <termin/physics_qopt/articulation3d_dynamics.hpp>
#include <termin/physics_qopt/multibody3d.hpp>

#include "test_check.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

using namespace termin;
using namespace termin::physics_qopt;
using namespace termin::robotics;

namespace {

    constexpr double kTolerance = 1e-10;

    void check_near(double actual, double expected, double tolerance = kTolerance) {
        if (std::abs(actual - expected) > tolerance) {
            std::fprintf(
                stderr, "actual=%.17g expected=%.17g error=%.17g\n", actual, expected, std::abs(actual - expected));
        }
        TERMIN_QOPT_CHECK(std::abs(actual - expected) <= tolerance);
    }

    SpatialInertia3 unit_inertia() {
        return {1.0, {1.0, 1.0, 1.0}, Pose3::identity()};
    }

    DynamicsSystemStepOptions step_options(double time_step = 0.01) {
        return {
            .time_step = time_step,
            .position_tolerance = 1e-10,
            .velocity_tolerance = 1e-10,
            .max_position_iterations = 10,
        };
    }

    template <typename Contribution>
    Contribution* add(DynamicsSystem& system, std::unique_ptr<Contribution> contribution) {
        Contribution* result = contribution.get();
        TERMIN_QOPT_CHECK(system.add_contribution(std::move(contribution)) == DynamicsSystemDiagnostic::None);
        return result;
    }

    Contact3D
    ground_contact(std::uint64_t key, RigidBody3DContribution& body, double gap, std::uint64_t group_key = 0) {
        return {
            .key = key,
            .group_key = {group_key, 0},
            .endpoint_a = ContactEndpoint3D::static_world(Vec3::zero()),
            .endpoint_b = ContactEndpoint3D::rigid_body(body, Vec3::zero()),
            .normal_from_a_to_b_world = Vec3::unit_y(),
            .signed_gap = gap,
        };
    }

    void test_body_static_assembly() {
        RigidBody3DContribution body(unit_inertia(),
                                     {Pose3::translation(0.0, 0.25, 0.0), {{0.3, -0.4, 0.5}, {0.6, -0.7, 0.8}}});
        ContactSet3DContribution contacts("assembly-contact");
        TERMIN_QOPT_CHECK(contacts.set_contacts({ground_contact(17, body, 0.25)}) == Contact3DDiagnostic::None);

        DynamicsTopology topology;
        TERMIN_QOPT_CHECK(body.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(contacts.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(topology.finalize() == AssemblyDiagnostic::None);
        DynamicsUnilateralTopology unilateral_topology;
        TERMIN_QOPT_CHECK(contacts.register_unilateral_constraints(unilateral_topology, 0.1) ==
                          AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(unilateral_topology.finalize() == AssemblyDiagnostic::None);

        std::array<double, 36> mass{};
        std::array<double, 6> load{};
        std::array<double, 6> unilateral_jacobian{};
        std::array<double, 1> unilateral_limit{};
        DynamicsAssembly assembly(topology,
                                  unilateral_topology,
                                  {
                                      DenseMatrixView::row_major(mass.data(), 6, 6),
                                      {load.data(), load.size(), 1},
                                      DenseMatrixView::row_major(nullptr, 0, 6),
                                      {},
                                      DenseMatrixView::row_major(unilateral_jacobian.data(), 1, 6),
                                      {unilateral_limit.data(), unilateral_limit.size(), 1},
                                  });
        TERMIN_QOPT_CHECK(assembly.valid());
        TERMIN_QOPT_CHECK(assembly.clear() == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(contacts.assemble(assembly, DynamicsAssemblyPhase::PositionProjection) ==
                          AssemblyDiagnostic::None);
        const std::array<double, 6> expected{0.0, -1.0, 0.0, 0.0, 0.0, 0.0};
        for (std::size_t index = 0; index < expected.size(); ++index) {
            check_near(unilateral_jacobian[index], expected[index]);
        }
        check_near(unilateral_limit[0], 0.25);

        TERMIN_QOPT_CHECK(assembly.clear() == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(contacts.assemble(assembly, DynamicsAssemblyPhase::VelocityProjection) ==
                          AssemblyDiagnostic::None);
        check_near(unilateral_limit[0], 2.5);
        TERMIN_QOPT_CHECK(contacts.states().size() == 1);
        check_near(contacts.states()[0].normal_velocity, -0.7);
    }

    void test_two_dynamic_endpoints_accumulate() {
        RigidBody3DContribution body_a(unit_inertia());
        RigidBody3DContribution body_b(unit_inertia());
        ContactSet3DContribution contacts;
        TERMIN_QOPT_CHECK(contacts.set_contacts({{
                              .key = 3,
                              .endpoint_a = ContactEndpoint3D::rigid_body(body_a, Vec3::zero()),
                              .endpoint_b = ContactEndpoint3D::rigid_body(body_b, Vec3::zero()),
                              .normal_from_a_to_b_world = Vec3::unit_x(),
                              .signed_gap = 0.0,
                          }}) == Contact3DDiagnostic::None);

        DynamicsTopology topology;
        TERMIN_QOPT_CHECK(body_a.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(body_b.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(topology.finalize() == AssemblyDiagnostic::None);
        DynamicsUnilateralTopology unilateral_topology;
        TERMIN_QOPT_CHECK(contacts.register_unilateral_constraints(unilateral_topology, 0.01) ==
                          AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(unilateral_topology.finalize() == AssemblyDiagnostic::None);
        std::array<double, 144> mass{};
        std::array<double, 12> load{};
        std::array<double, 12> row{};
        std::array<double, 1> limit{};
        DynamicsAssembly assembly(topology,
                                  unilateral_topology,
                                  {
                                      DenseMatrixView::row_major(mass.data(), 12, 12),
                                      {load.data(), load.size(), 1},
                                      DenseMatrixView::row_major(nullptr, 0, 12),
                                      {},
                                      DenseMatrixView::row_major(row.data(), 1, 12),
                                      {limit.data(), limit.size(), 1},
                                  });
        TERMIN_QOPT_CHECK(assembly.clear() == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(contacts.assemble(assembly, DynamicsAssemblyPhase::VelocityProjection) ==
                          AssemblyDiagnostic::None);
        check_near(row[0], 1.0);
        check_near(row[6], -1.0);
        for (std::size_t index = 1; index < 6; ++index) {
            check_near(row[index], 0.0);
            check_near(row[index + 6], 0.0);
        }
    }

    void test_split_position_correction() {
        DynamicsSystem system;
        auto* body = add(system,
                         std::make_unique<RigidBody3DContribution>(
                             unit_inertia(), RigidBody3DState{Pose3::translation(0.0, -0.1, 0.0), Screw3::zero()}));
        auto contacts = std::make_unique<ContactSet3DContribution>("ground");
        ContactSet3DContribution* contact_set = contacts.get();
        TERMIN_QOPT_CHECK(contacts->set_contacts({ground_contact(1, *body, -0.1)}) == Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);

        const DynamicsSystemStepResult result = system.step(step_options());
        TERMIN_QOPT_CHECK(result.ok());
        TERMIN_QOPT_CHECK(result.position_iterations >= 1);
        check_near(body->state().pose.lin.y, 0.0, 2e-10);
        check_near(body->state().velocity_local.lin.y, 0.0, 2e-10);
        TERMIN_QOPT_CHECK(contact_set->states().size() == 1);
        check_near(contact_set->states()[0].signed_gap, 0.0, 2e-10);
        check_near(contact_set->states()[0].normal_impulse, 0.0, 2e-10);
    }

    void test_impact_and_removal() {
        DynamicsSystem system;
        auto* body =
            add(system,
                std::make_unique<RigidBody3DContribution>(
                    unit_inertia(), RigidBody3DState{Pose3::translation(0.0, 0.0, 0.0), {{}, {0.0, -2.0, 0.0}}}));
        auto contacts = std::make_unique<ContactSet3DContribution>("impact");
        ContactSet3DContribution* contact_set = contacts.get();
        TERMIN_QOPT_CHECK(contacts->set_contacts({ground_contact(5, *body, 0.0)}) == Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);

        const double energy_before = body->total_energy();
        const DynamicsSystemStepResult impact = system.step(step_options());
        if (!impact.ok()) {
            std::fprintf(stderr,
                         "impact failed: status=%s diagnostic=%s qp=%s position=%.17g "
                         "velocity=%.17g iterations=%zu\n",
                         qp_status_name(impact.status).data(),
                         dynamics_system_diagnostic_name(impact.diagnostic).data(),
                         qp_diagnostic_name(impact.velocity_projection.diagnostic).data(),
                         impact.position_constraint_linf,
                         impact.velocity_constraint_linf,
                         impact.position_iterations);
            std::fprintf(stderr,
                         "qp residuals: stationarity=%.17g equality=%.17g "
                         "inequality=%.17g dual=%.17g complementarity=%.17g "
                         "active=%zu iterations=%zu\n",
                         impact.velocity_projection.stationarity_linf,
                         impact.velocity_projection.equality_linf,
                         impact.velocity_projection.inequality_linf,
                         impact.velocity_projection.dual_linf,
                         impact.velocity_projection.complementarity_linf,
                         impact.velocity_projection.active_set_size,
                         impact.velocity_projection.iterations);
        }
        TERMIN_QOPT_CHECK(impact.ok());
        check_near(body->state().pose.lin.y, 0.0, 2e-10);
        check_near(body->state().velocity_local.lin.y, 0.0, 2e-10);
        TERMIN_QOPT_CHECK(contact_set->states()[0].normal_impulse > 0.0);
        check_near(contact_set->states()[0].normal_impulse, 2.0, 2e-9);
        TERMIN_QOPT_CHECK(contact_set->states()[0].active);
        TERMIN_QOPT_CHECK(body->total_energy() <= energy_before + 1e-10);

        TERMIN_QOPT_CHECK(contact_set->set_contacts({}) == Contact3DDiagnostic::None);
        TERMIN_QOPT_CHECK(system.step(step_options()).ok());
        TERMIN_QOPT_CHECK(contact_set->states().empty());
    }

    void test_resting_support_and_separation() {
        DynamicsSystem system;
        auto* body =
            add(system,
                std::make_unique<RigidBody3DContribution>(unit_inertia(), RigidBody3DState{}, Vec3{0.0, -9.81, 0.0}));
        auto contacts = std::make_unique<ContactSet3DContribution>("support");
        ContactSet3DContribution* contact_set = contacts.get();
        TERMIN_QOPT_CHECK(contacts->set_contacts({ground_contact(9, *body, 0.0)}) == Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);

        TERMIN_QOPT_CHECK(system.step(step_options()).ok());
        check_near(body->state().pose.lin.y, 0.0, 2e-10);
        check_near(body->state().velocity_local.lin.y, 0.0, 2e-10);
        check_near(contact_set->states()[0].normal_reaction, 9.81, 2e-8);

        TERMIN_QOPT_CHECK(body->set_gravity_world(Vec3::zero()) == Multibody3DDiagnostic::None);
        RigidBody3DState separating = body->state();
        separating.velocity_local.lin = {1.25, 1.0, 0.0};
        TERMIN_QOPT_CHECK(body->set_state(separating) == Multibody3DDiagnostic::None);
        Contact3D frictional_contact = ground_contact(9, *body, 0.0);
        frictional_contact.friction_coefficient = 0.5;
        TERMIN_QOPT_CHECK(contact_set->set_contacts({frictional_contact}) == Contact3DDiagnostic::None);
        const auto separated = system.step(step_options());
        TERMIN_QOPT_CHECK(separated.ok() && separated.friction_contact_count == 1);
        TERMIN_QOPT_CHECK(separated.friction_projection.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(separated.friction_projection.diagnostic == QpDiagnostic::SolveSkipped);
        TERMIN_QOPT_CHECK(std::isnan(separated.friction_projection.stationarity_linf));
        TERMIN_QOPT_CHECK(std::isnan(separated.friction_projection.equality_linf));
        check_near(body->state().velocity_local.lin.x, 1.25, 2e-10);
        check_near(body->state().velocity_local.lin.y, 1.0, 2e-10);
        check_near(contact_set->states()[0].normal_impulse, 0.0, 2e-10);
        check_near(contact_set->states()[0].friction_work, 0.0, 2e-10);
        TERMIN_QOPT_CHECK(!contact_set->states()[0].active);
    }

    void test_ground_coulomb_friction(ContactStepScheme scheme) {
        DynamicsSystem system;
        auto* body =
            add(system,
                std::make_unique<RigidBody3DContribution>(
                    unit_inertia(), RigidBody3DState{Pose3::identity(), {{}, {1.0, 0.0, 0.0}}}, Vec3{0.0, -9.81, 0.0}));
        auto contacts = std::make_unique<ContactSet3DContribution>("friction");
        ContactSet3DContribution* contact_set = contacts.get();
        Contact3D contact = ground_contact(40, *body, 0.0);
        contact.friction_coefficient = 0.5;
        TERMIN_QOPT_CHECK(contacts->set_contacts({contact}) == Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);

        auto options = step_options();
        options.contact_step_scheme = scheme;
        const DynamicsSystemStepResult sliding_result = system.step(options);
        TERMIN_QOPT_CHECK(sliding_result.ok());
        TERMIN_QOPT_CHECK(sliding_result.friction_projection.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(sliding_result.friction_contact_count == 1);
        TERMIN_QOPT_CHECK(sliding_result.friction_cone_facets == 6);
        const double normal_impulse = 9.81 * 0.01;
        check_near(contact_set->states()[0].normal_impulse, normal_impulse, 2e-8);
        check_near(body->state().velocity_local.lin.x, 1.0 - 0.5 * normal_impulse, 2e-8);
        // At this translating contact the friction impulse changes only x velocity.
        // The predicted endpoint travels the full initial speed times dt. The
        // midpoint correction additionally advances by half the velocity change times dt.
        const bool corrected = scheme == ContactStepScheme::CorrectedEndpoint;
        const double expected_x = options.time_step * (corrected ? 1.0 - 0.25 * normal_impulse : 1.0);
        check_near(body->state().pose.lin.x, expected_x);
        check_near(body->state().pose.lin.y, 0.0);
        TERMIN_QOPT_CHECK(sliding_result.endpoint_equality_factorizations == (corrected ? 2U : 1U));
        check_near(contact_set->states()[0].tangent_impulse_world.x, -0.5 * normal_impulse, 2e-8);
        TERMIN_QOPT_CHECK(contact_set->states()[0].friction_work < 0.0);
        TERMIN_QOPT_CHECK(contact_set->states()[0].sliding);

        RigidBody3DState slow = body->state();
        // Almost the full vertex impulse is needed, but it brings the foot to rest.
        const double sticking_speed = 0.998 * contact.friction_coefficient * normal_impulse;
        slow.velocity_local.lin = {sticking_speed, 0.0, 0.0};
        TERMIN_QOPT_CHECK(body->set_state(slow) == Multibody3DDiagnostic::None);
        DynamicsSystemStepOptions fine_options = options;
        fine_options.friction_cone_facets = 8;
        const DynamicsSystemStepResult sticking_result = system.step(fine_options);
        TERMIN_QOPT_CHECK(sticking_result.ok());
        TERMIN_QOPT_CHECK(sticking_result.friction_projection.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(sticking_result.friction_contact_count == 1);
        TERMIN_QOPT_CHECK(sticking_result.friction_cone_facets == 8);
        check_near(body->state().velocity_local.lin.x, 0.0, 2e-8);
        check_near(contact_set->states()[0].tangent_impulse_world.x, -sticking_speed, 2e-8);
        TERMIN_QOPT_CHECK(!contact_set->states()[0].sliding);

        // With contacts removed both schemes use the free-motion midpoint.
        TERMIN_QOPT_CHECK(contact_set->set_contacts({}) == Contact3DDiagnostic::None);
        const double initial_height = body->state().pose.lin.y;
        const double initial_speed = body->state().velocity_local.lin.y;
        const auto free_result = system.step(options);
        TERMIN_QOPT_CHECK(free_result.ok() && free_result.friction_contact_count == 0);
        TERMIN_QOPT_CHECK(free_result.friction_projection.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(free_result.friction_projection.diagnostic == QpDiagnostic::SolveSkipped);
        TERMIN_QOPT_CHECK(free_result.endpoint_equality_factorizations == 1);
        check_near(body->state().pose.lin.y,
                   initial_height + options.time_step * (initial_speed - 0.5 * 9.81 * options.time_step));
        check_near(body->state().velocity_local.lin.y, initial_speed - 9.81 * options.time_step);
    }

    void test_sliding_on_polygon_faces() {
        for (const std::size_t facets : {6U, 8U, 16U}) {
            const double half_facet = std::numbers::pi / static_cast<double>(facets);
            const Vec3 direction{std::cos(half_facet), 0.0, std::sin(half_facet)};
            DynamicsSystem system;
            auto* body =
                add(system,
                    std::make_unique<RigidBody3DContribution>(
                        unit_inertia(), RigidBody3DState{Pose3::identity(), {{}, direction}}, Vec3{0.0, -9.81, 0.0}));
            auto* contacts = add(system, std::make_unique<ContactSet3DContribution>("polygon-face"));
            Contact3D contact = ground_contact(40, *body, 0.0);
            contact.friction_coefficient = 0.5;
            TERMIN_QOPT_CHECK(contacts->set_contacts({contact}) == Contact3DDiagnostic::None);
            TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);
            auto options = step_options();
            options.friction_cone_facets = facets;
            TERMIN_QOPT_CHECK(system.step(options).ok());
            const auto& state = contacts->states()[0];
            const double face_impulse = contact.friction_coefficient * state.normal_impulse * std::cos(half_facet);
            check_near(state.tangent_impulse_world.norm(), face_impulse);
            check_near(state.tangent_velocity_world.norm(), 1.0 - face_impulse);
            TERMIN_QOPT_CHECK(state.sliding);

            // A persisted contact with friction switched off no longer reports the previous slip.
            contact.friction_coefficient = 0.0;
            TERMIN_QOPT_CHECK(contacts->set_contacts({contact}) == Contact3DDiagnostic::None);
            TERMIN_QOPT_CHECK(system.step(options).ok());
            TERMIN_QOPT_CHECK(!contacts->states()[0].sliding);
            check_near(contacts->states()[0].tangent_impulse_world.norm(), 0.0);
        }
    }

    void test_sliding_distinguishes_equal_length_impulses_near_a_vertex() {
        RigidBody3DContribution body(unit_inertia(), {Pose3::identity(), {{}, {-1, 0, 1}}});
        ContactSet3DContribution contacts;
        Contact3D contact = ground_contact(42, body, 0);
        contact.friction_coefficient = 1.0;
        TERMIN_QOPT_CHECK(contacts.set_contacts({contact}) == Contact3DDiagnostic::None);
        DynamicsTopology topology;
        TERMIN_QOPT_CHECK(body.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(contacts.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(topology.finalize() == AssemblyDiagnostic::None);
        DynamicsUnilateralTopology unilateral;
        TERMIN_QOPT_CHECK(contacts.register_unilateral_constraints(unilateral, 0.01) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(unilateral.finalize() == AssemblyDiagnostic::None);
        DynamicsFrictionTopology friction;
        TERMIN_QOPT_CHECK(contacts.register_friction_contacts(friction, 0.01) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(friction.finalize(4) == AssemblyDiagnostic::None);

        // For unit capacity the square has |p1|+|p2| <= 1. Both impulses
        // exceed its inradius and have the same length; only the second touches a facet.
        const double radius = std::hypot(0.75, 0.25);
        const double normal = 1.0, work = -1.0;
        const auto check = [&](std::array<double, 2> impulse, bool expected_sliding) {
            contacts.apply_friction_solution(friction, {&normal, 1}, {impulse.data(), 2}, {&work, 1});
            TERMIN_QOPT_CHECK(contacts.diagnostic() == Contact3DDiagnostic::None);
            const auto& state = contacts.states().front();
            check_near(state.tangent_velocity_world.norm(), std::sqrt(2.0));
            check_near(state.tangent_impulse_world.norm(), radius);
            TERMIN_QOPT_CHECK(state.sliding == expected_sliding);
        };
        check({radius, 0.0}, false);
        check({0.75, 0.25}, true);
    }

    struct ForcedContactResult {
        double displacement = 0.0;
        double tangent_speed = 0.0;
        double tangent_impulse = 0.0;
        bool sliding = false;
    };

    ForcedContactResult run_forced_ground_contact(double friction_coefficient,
                                                 DynamicsSystemStepOptions options = step_options(0.002),
                                                 std::size_t step_count = 5000) {
        DynamicsSystem system;
        auto* body =
            add(system,
                std::make_unique<RigidBody3DContribution>(unit_inertia(), RigidBody3DState{}, Vec3{0.0, -9.81, 0.0}));
        add(system, std::make_unique<ForceOnBody3DContribution>(*body, Screw3{Vec3::zero(), {1.0, 0.0, 0.0}}));
        auto contacts = std::make_unique<ContactSet3DContribution>("forced-friction");
        ContactSet3DContribution* contact_set = contacts.get();
        Contact3D contact = ground_contact(41, *body, 0.0, 81);
        contact.friction_coefficient = friction_coefficient;
        TERMIN_QOPT_CHECK(contacts->set_contacts({contact}) == Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);

        for (std::size_t step = 0; step < step_count; ++step) {
            TERMIN_QOPT_CHECK(system.step(options).ok());
        }

        const ContactState3D& state = contact_set->states()[0];
        return {
            .displacement = body->state().pose.lin.x,
            .tangent_speed = state.tangent_velocity_world.norm(),
            .tangent_impulse = state.tangent_impulse_world.norm(),
            .sliding = state.sliding,
        };
    }

    void test_sticking_contact_does_not_accumulate_tangential_drift() {
        const ForcedContactResult sticking = run_forced_ground_contact(0.5);
        const ForcedContactResult sliding = run_forced_ground_contact(0.05);

        check_near(sticking.displacement, 0.0, 1e-8);
        check_near(sticking.tangent_speed, 0.0, 1e-8);
        check_near(sticking.tangent_impulse, 0.002, 1e-8);
        TERMIN_QOPT_CHECK(!sticking.sliding);

        TERMIN_QOPT_CHECK(sliding.displacement > 1.0);
        TERMIN_QOPT_CHECK(sliding.tangent_speed > 0.1);
        TERMIN_QOPT_CHECK(sliding.tangent_impulse < sticking.tangent_impulse);
        TERMIN_QOPT_CHECK(sliding.sliding);
    }

    void test_predicted_endpoint_sticking_displacement() {
        // The free position predictor includes a = 1 m/s² even while the
        // contact impulse cancels the final tangent velocity on every step.
        for (const double dt : {0.0005, 0.001, 0.002}) {
            auto options = step_options(dt);
            options.contact_step_scheme = ContactStepScheme::PredictedEndpoint;
            const auto steps = static_cast<std::size_t>(std::lround(1.0 / dt));
            const auto result = run_forced_ground_contact(0.5, options, steps);
            check_near(result.displacement, steps * 0.5 * dt * dt, 1e-9);
            check_near(result.tangent_speed, 0.0, 1e-8);
            TERMIN_QOPT_CHECK(!result.sliding);
        }
    }

    void test_persistent_contact_cache_and_warm_start() {
        DynamicsSystem system;
        auto* body =
            add(system,
                std::make_unique<RigidBody3DContribution>(unit_inertia(), RigidBody3DState{}, Vec3{0.0, -9.81, 0.0}));
        auto contacts = std::make_unique<ContactSet3DContribution>("persistent");
        ContactSet3DContribution* contact_set = contacts.get();
        int queries = 0;
        const auto is_live = [&queries](const ContactGroup3D& group) {
            ++queries;
            return group == ContactGroup3D{77, 0};
        };
        TERMIN_QOPT_CHECK(contacts->set_contacts({ground_contact(9, *body, 0.0, 77)}, is_live) ==
                          Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);

        const DynamicsSystemStepResult first = system.step(step_options());
        TERMIN_QOPT_CHECK(first.ok());
        TERMIN_QOPT_CHECK(contact_set->cached_contact_count() == 1);
        TERMIN_QOPT_CHECK(contact_set->states()[0].active);

        // The geometric query missed the exactly touching pair, but the pair
        // itself remains live. The cached material points keep the row alive.
        TERMIN_QOPT_CHECK(queries == 0);
        TERMIN_QOPT_CHECK(contact_set->set_contacts({}, is_live) == Contact3DDiagnostic::None);
        TERMIN_QOPT_CHECK(queries == 1);
        TERMIN_QOPT_CHECK(contact_set->contacts().size() == 1);
        const DynamicsSystemStepResult second = system.step(step_options());
        TERMIN_QOPT_CHECK(second.ok());
        TERMIN_QOPT_CHECK(contact_set->warm_started_contact_count() == 1);
        TERMIN_QOPT_CHECK(second.velocity_projection.iterations <= first.velocity_projection.iterations);
        check_near(contact_set->states()[0].normal_reaction, 9.81, 2e-8);

        // A fresh feature in the same live group replaces, rather than
        // accumulating with, the old feature.
        TERMIN_QOPT_CHECK(contact_set->set_contacts({ground_contact(10, *body, 0.0, 77)}, is_live) ==
                          Contact3DDiagnostic::None);
        TERMIN_QOPT_CHECK(contact_set->contacts().size() == 1);
        TERMIN_QOPT_CHECK(queries == 1);
        TERMIN_QOPT_CHECK(contact_set->contacts()[0].key == 10);
        TERMIN_QOPT_CHECK(contact_set->cached_contact_count() == 0);

        TERMIN_QOPT_CHECK(system.step(step_options()).ok());
        TERMIN_QOPT_CHECK(contact_set->cached_contact_count() == 1);
        TERMIN_QOPT_CHECK(contact_set->set_contacts({}, {}) == Contact3DDiagnostic::None);
        TERMIN_QOPT_CHECK(contact_set->contacts().empty());
        TERMIN_QOPT_CHECK(contact_set->cached_contact_count() == 0);
    }

    void test_contact_cache_order_capacity_and_rollback() {
        RigidBody3DContribution body(unit_inertia());
        ContactSet3DContribution ordered;
        TERMIN_QOPT_CHECK(ordered.set_contacts({ground_contact(30, body, 0.0),
                                                ground_contact(10, body, 0.0),
                                                ground_contact(20, body, 0.0)}) == Contact3DDiagnostic::None);
        TERMIN_QOPT_CHECK(ordered.contacts()[0].key == 10);
        TERMIN_QOPT_CHECK(ordered.contacts()[1].key == 20);
        TERMIN_QOPT_CHECK(ordered.contacts()[2].key == 30);
        TERMIN_QOPT_CHECK(ordered.set_maximum_cached_contacts(3));
        TERMIN_QOPT_CHECK(ordered.set_contacts({ground_contact(1, body, 0.0),
                                                ground_contact(2, body, 0.0),
                                                ground_contact(3, body, 0.0),
                                                ground_contact(4, body, 0.0)}) ==
                          Contact3DDiagnostic::CacheCapacityExceeded);

        DynamicsSystem system;
        auto* dynamic_body =
            add(system,
                std::make_unique<RigidBody3DContribution>(unit_inertia(), RigidBody3DState{}, Vec3{0.0, -9.81, 0.0}));
        auto contacts = std::make_unique<ContactSet3DContribution>("rollback-cache");
        ContactSet3DContribution* contact_set = contacts.get();
        TERMIN_QOPT_CHECK(contacts->set_contacts({ground_contact(1, *dynamic_body, 0.0, 99)}) ==
                          Contact3DDiagnostic::None);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);
        TERMIN_QOPT_CHECK(system.step(step_options()).ok());
        TERMIN_QOPT_CHECK(contact_set->cached_contact_count() == 1);

        Contact3D invalid = ground_contact(1, *dynamic_body, 0.0, 99);
        invalid.normal_from_a_to_b_world = {0.0, 2.0, 0.0};
        TERMIN_QOPT_CHECK(contact_set->set_contacts({invalid}) == Contact3DDiagnostic::InvalidNormal);
        TERMIN_QOPT_CHECK(!system.step(step_options()).ok());
        TERMIN_QOPT_CHECK(contact_set->cached_contact_count() == 0);
    }

    void test_articulation_endpoint() {
        std::vector<ArticulationUnit3D> units{
            {
                .parent_unit = articulation_root_frame,
                .parent_to_unit_zero = Pose3::identity(),
                .motion_twist_at_unit = {Vec3::zero(), Vec3::unit_y()},
                .inertia = unit_inertia(),
            },
        };
        Articulation3D model(std::move(units), {{0.2}, {-0.3}});
        Articulation3DDynamicsContribution articulation(model);
        DynamicsTopology topology;
        TERMIN_QOPT_CHECK(articulation.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(topology.finalize() == AssemblyDiagnostic::None);
        const ContactEndpoint3D endpoint = ContactEndpoint3D::articulation_unit(articulation, 0, Vec3::zero());
        const PointKinematics3DResult result = endpoint.point_kinematics();
        TERMIN_QOPT_CHECK(result.ok());
        TERMIN_QOPT_CHECK(result.value.dof_count() == 1);
        check_near(result.value.position_world.y, 0.2);
        check_near(result.value.velocity_world.y, -0.3);
    }

    void test_articulation_contact_rows() {
        RigidBody3DContribution body(unit_inertia());
        std::vector<ArticulationUnit3D> units{
            {
                .parent_unit = articulation_root_frame,
                .parent_to_unit_zero = Pose3::identity(),
                .motion_twist_at_unit = {Vec3::zero(), Vec3::unit_y()},
                .inertia = unit_inertia(),
            },
        };
        Articulation3D model(std::move(units), {{0.0}, {0.0}});
        Articulation3DDynamicsContribution articulation(model);
        ContactSet3DContribution contacts("mixed-rows");
        TERMIN_QOPT_CHECK(contacts.set_contacts({
                              {
                                  .key = 20,
                                  .endpoint_a = ContactEndpoint3D::static_world(Vec3::zero()),
                                  .endpoint_b = ContactEndpoint3D::articulation_unit(articulation, 0, Vec3::zero()),
                                  .normal_from_a_to_b_world = Vec3::unit_y(),
                                  .signed_gap = 0.0,
                              },
                              {
                                  .key = 21,
                                  .endpoint_a = ContactEndpoint3D::rigid_body(body, Vec3::zero()),
                                  .endpoint_b = ContactEndpoint3D::articulation_unit(articulation, 0, Vec3::zero()),
                                  .normal_from_a_to_b_world = Vec3::unit_y(),
                                  .signed_gap = 0.0,
                              },
                          }) == Contact3DDiagnostic::None);

        DynamicsTopology topology;
        TERMIN_QOPT_CHECK(body.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(articulation.register_topology(topology) == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(topology.finalize() == AssemblyDiagnostic::None);
        DynamicsUnilateralTopology unilateral_topology;
        TERMIN_QOPT_CHECK(contacts.register_unilateral_constraints(unilateral_topology, 0.01) ==
                          AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(unilateral_topology.finalize() == AssemblyDiagnostic::None);

        std::array<double, 49> mass{};
        std::array<double, 7> load{};
        std::array<double, 14> rows{};
        std::array<double, 2> limits{};
        DynamicsAssembly assembly(topology,
                                  unilateral_topology,
                                  {
                                      DenseMatrixView::row_major(mass.data(), 7, 7),
                                      {load.data(), load.size(), 1},
                                      DenseMatrixView::row_major(nullptr, 0, 7),
                                      {},
                                      DenseMatrixView::row_major(rows.data(), 2, 7),
                                      {limits.data(), limits.size(), 1},
                                  });
        TERMIN_QOPT_CHECK(assembly.clear() == AssemblyDiagnostic::None);
        TERMIN_QOPT_CHECK(contacts.assemble(assembly, DynamicsAssemblyPhase::VelocityProjection) ==
                          AssemblyDiagnostic::None);
        for (std::size_t column = 0; column < 6; ++column) {
            check_near(rows[column], 0.0);
        }
        check_near(rows[6], -1.0);
        check_near(rows[7], 0.0);
        check_near(rows[8], 1.0);
        for (std::size_t column = 9; column < 13; ++column) {
            check_near(rows[column], 0.0);
        }
        check_near(rows[13], -1.0);
    }

    void test_validation() {
        RigidBody3DContribution body(unit_inertia());
        ContactSet3DContribution contacts;
        Contact3D contact = ground_contact(1, body, 0.0);
        contact.normal_from_a_to_b_world = {0.0, 2.0, 0.0};
        TERMIN_QOPT_CHECK(contacts.set_contacts({contact}) == Contact3DDiagnostic::InvalidNormal);

        contact = ground_contact(1, body, 0.0);
        contact.signed_gap = std::numeric_limits<double>::quiet_NaN();
        TERMIN_QOPT_CHECK(contacts.set_contacts({contact}) == Contact3DDiagnostic::NonFiniteGap);

        contact = ground_contact(1, body, 0.0);
        TERMIN_QOPT_CHECK(contacts.set_contacts({contact, contact}) == Contact3DDiagnostic::DuplicateKey);

        contact.endpoint_b = ContactEndpoint3D::static_world(Vec3::unit_y());
        TERMIN_QOPT_CHECK(contacts.set_contacts({contact}) == Contact3DDiagnostic::InvalidEndpointPair);

        contact = ground_contact(1, body, 0.0);
        contact.friction_coefficient = -0.1;
        TERMIN_QOPT_CHECK(contacts.set_contacts({contact}) == Contact3DDiagnostic::InvalidFrictionCoefficient);
    }

    void test_invalid_contact_step_is_transactional() {
        DynamicsSystem system;
        auto* body = add(system, std::make_unique<RigidBody3DContribution>(unit_inertia()));
        auto contacts = std::make_unique<ContactSet3DContribution>("invalid-step");
        Contact3D invalid = ground_contact(1, *body, 0.0);
        invalid.normal_from_a_to_b_world = Vec3{0.0, 3.0, 0.0};
        TERMIN_QOPT_CHECK(contacts->set_contacts({invalid}) == Contact3DDiagnostic::InvalidNormal);
        add(system, std::move(contacts));
        TERMIN_QOPT_CHECK(system.finalize() == DynamicsSystemDiagnostic::None);
        const RigidBody3DState before = body->state();
        const DynamicsSystemStepResult result = system.step(step_options());
        TERMIN_QOPT_CHECK(!result.ok());
        check_near(body->state().pose.lin.y, before.pose.lin.y);
        check_near(body->state().velocity_local.lin.y, before.velocity_local.lin.y);
    }

} // namespace

int main() {
    test_body_static_assembly();
    test_two_dynamic_endpoints_accumulate();
    test_split_position_correction();
    test_impact_and_removal();
    test_resting_support_and_separation();
    test_ground_coulomb_friction(ContactStepScheme::CorrectedEndpoint);
    test_ground_coulomb_friction(ContactStepScheme::PredictedEndpoint);
    test_sliding_on_polygon_faces();
    test_sliding_distinguishes_equal_length_impulses_near_a_vertex();
    test_sticking_contact_does_not_accumulate_tangential_drift();
    test_predicted_endpoint_sticking_displacement();
    test_persistent_contact_cache_and_warm_start();
    test_contact_cache_order_capacity_and_rollback();
    test_articulation_endpoint();
    test_articulation_contact_rows();
    test_validation();
    test_invalid_contact_step_is_transactional();
    return 0;
}
