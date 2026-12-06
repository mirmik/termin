#include "test_check.hpp"

#include <array>
#include <cmath>
#include <numbers>
#include <vector>

#include <termin/physics_qopt/contact_friction.hpp>

namespace {
    using namespace termin::physics_qopt;

    void check_near(double actual, double expected, double tolerance) {
        if (std::abs(actual - expected) > tolerance) {
            std::fprintf(stderr, "actual=%.17g expected=%.17g error=%.17g\n", actual, expected, actual - expected);
            TERMIN_QOPT_CHECK(false);
        }
    }

    struct OneContactFixture {
        std::array<double, 9> mass{
            1.0,
            0.0,
            0.0,
            0.0,
            1.0,
            0.0,
            0.0,
            0.0,
            1.0,
        };
        std::array<double, 3> velocity{1.0, 0.0, 0.0};
        std::array<double, 3> normal{0.0, 0.0, 1.0};
        std::array<double, 1> minimum_normal_velocity{0.0};
        std::array<std::size_t, 1> normal_rows{0};
        std::array<double, 6> tangents{
            1.0,
            0.0,
            0.0,
            0.0,
            1.0,
            0.0,
        };
        std::array<double, 1> normal_impulse{1.0};
        std::array<double, 1> coefficient{1.0};
        std::array<double, 3> solved_velocity{};
        std::array<double, 2> tangent_impulse{};
        std::array<double, 1> solved_normal_impulse{};
        std::array<double, 1> work{};

        ContactFrictionProblemView problem() const {
            return {
                ConstDenseMatrixView::row_major(mass.data(), 3, 3),
                ConstDenseMatrixView::row_major(nullptr, 0, 3),
                {velocity.data(), velocity.size(), 1},
                ConstDenseMatrixView::row_major(normal.data(), 1, 3),
                {minimum_normal_velocity.data(), 1, 1},
                ConstDenseMatrixView::row_major(normal.data(), 1, 3),
                {normal_rows.data(), normal_rows.size()},
                ConstDenseMatrixView::row_major(tangents.data(), 2, 3),
                {normal_impulse.data(), 1, 1},
                {coefficient.data(), 1, 1},
            };
        }

        ContactFrictionSolutionView solution() {
            return {
                {solved_velocity.data(), solved_velocity.size(), 1},
                {tangent_impulse.data(), tangent_impulse.size(), 1},
                {solved_normal_impulse.data(), solved_normal_impulse.size(), 1},
                {work.data(), work.size(), 1},
            };
        }
    };

    void check_skipped(const QpSolveResult& result) {
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(result.diagnostic == QpDiagnostic::SolveSkipped);
        TERMIN_QOPT_CHECK(result.iterations == 0);
        TERMIN_QOPT_CHECK(std::isnan(result.stationarity_linf));
        TERMIN_QOPT_CHECK(std::isnan(result.equality_linf));
        TERMIN_QOPT_CHECK(std::isnan(result.inequality_linf));
        TERMIN_QOPT_CHECK(std::isnan(result.dual_linf));
        TERMIN_QOPT_CHECK(std::isnan(result.complementarity_linf));
    }

    void test_no_contacts_skips_friction() {
        OneContactFixture fixture;
        const std::array<double, 3> lock_y{0.0, 1.0, 0.0};
        auto problem = fixture.problem();
        problem.bilateral_jacobian = ConstDenseMatrixView::row_major(lock_y.data(), 1, 3);
        problem.contact_normal_jacobian = ConstDenseMatrixView::row_major(nullptr, 0, 3);
        problem.contact_normal_rows = {};
        problem.tangent_jacobian = ConstDenseMatrixView::row_major(nullptr, 0, 3);
        problem.normal_impulse = {};
        problem.friction_coefficient = {};
        double bilateral_impulse = 7.0;
        const auto result = solve_contact_friction(
            problem,
            {
                .velocity = {fixture.solved_velocity.data(), fixture.solved_velocity.size(), 1},
                .bilateral_impulse = {&bilateral_impulse, 1, 1},
            });
        check_skipped(result);
        TERMIN_QOPT_CHECK(qp_diagnostic_name(result.diagnostic) == "solve_skipped");
        TERMIN_QOPT_CHECK(fixture.solved_velocity == fixture.velocity);
        TERMIN_QOPT_CHECK(bilateral_impulse == 0.0);
    }

    void test_zero_capacity_is_exact_noop() {
        const std::array<double, 3> lock_y{0.0, 1.0, 0.0};
        for (const bool zero_coefficient : {true, false}) {
            OneContactFixture fixture;
            fixture.velocity = {1.25, 0.0, 0.0};
            fixture.coefficient[0] = zero_coefficient ? 0.0 : 1.0;
            fixture.normal_impulse[0] = zero_coefficient ? 1.0 : 0.0;
            fixture.solved_normal_impulse[0] = 7.0;
            fixture.tangent_impulse = {7.0, 7.0};
            fixture.work[0] = 7.0;
            double bilateral_impulse = 7.0;
            auto problem = fixture.problem();
            problem.bilateral_jacobian = ConstDenseMatrixView::row_major(lock_y.data(), 1, 3);
            auto solution = fixture.solution();
            solution.bilateral_impulse = {&bilateral_impulse, 1, 1};

            check_skipped(solve_contact_friction(problem, solution));
            TERMIN_QOPT_CHECK(fixture.solved_velocity == fixture.velocity);
            TERMIN_QOPT_CHECK(fixture.solved_normal_impulse == fixture.normal_impulse);
            TERMIN_QOPT_CHECK(fixture.tangent_impulse[0] == 0.0);
            TERMIN_QOPT_CHECK(fixture.tangent_impulse[1] == 0.0);
            TERMIN_QOPT_CHECK(fixture.work[0] == 0.0);
            TERMIN_QOPT_CHECK(bilateral_impulse == 0.0);
        }
    }

    void test_static_and_sliding_regimes() {
        OneContactFixture sticking;
        sticking.coefficient[0] = 2.0;
        QpSolveResult result = solve_contact_friction(sticking.problem(), sticking.solution());
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        check_near(sticking.solved_velocity[0], 0.0, 2e-10);
        check_near(sticking.solved_velocity[1], 0.0, 2e-10);
        check_near(sticking.tangent_impulse[0], -1.0, 2e-10);
        TERMIN_QOPT_CHECK(sticking.work[0] <= 1e-12);

        OneContactFixture sliding;
        sliding.coefficient[0] = 0.5;
        result = solve_contact_friction(sliding.problem(), sliding.solution());
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(result.diagnostic == QpDiagnostic::None);
        TERMIN_QOPT_CHECK(std::isfinite(result.stationarity_linf));
        TERMIN_QOPT_CHECK(std::isfinite(result.equality_linf));
        const double impulse_norm = std::hypot(sliding.tangent_impulse[0], sliding.tangent_impulse[1]);
        TERMIN_QOPT_CHECK(impulse_norm <= 0.5 + 2e-10);
        check_near(impulse_norm, 0.5, 2e-10);
        check_near(sliding.solved_velocity[0], 0.5, 2e-10);
        TERMIN_QOPT_CHECK(sliding.work[0] < 0.0);
    }

    void test_bilateral_impulse_balances_contact_momentum() {
        OneContactFixture fixture;
        fixture.mass[1] = fixture.mass[3] = 0.5;
        fixture.coefficient[0] = 0.5;
        const std::array<double, 3> lock_y{0.0, 1.0, 0.0};
        double bilateral_impulse = 0.0;
        auto problem = fixture.problem();
        problem.bilateral_jacobian = ConstDenseMatrixView::row_major(lock_y.data(), 1, 3);
        auto solution = fixture.solution();
        solution.bilateral_impulse = {&bilateral_impulse, 1, 1};

        TERMIN_QOPT_CHECK(solve_contact_friction(problem, solution).status == QpStatus::Optimal);
        check_near(fixture.solved_velocity[0], 0.5, 2e-10);
        check_near(fixture.solved_velocity[1], 0.0, 2e-10);
        check_near(fixture.tangent_impulse[0], -0.5, 2e-10);
        check_near(fixture.tangent_impulse[1], 0.0, 2e-10);
        check_near(bilateral_impulse, -0.25, 2e-10);
    }

    void test_rotated_tangent_basis() {
        constexpr double rotation = 0.37;
        for (const std::size_t facets : {6U, 8U, 16U, 32U}) {
            OneContactFixture reference;
            reference.velocity = {std::cos(0.21), std::sin(0.21), 0.0};
            reference.coefficient[0] = 0.45;
            TERMIN_QOPT_CHECK(
                solve_contact_friction(reference.problem(), reference.solution(), {.cone_facets = facets}).status ==
                QpStatus::Optimal);

            OneContactFixture rotated = reference;
            rotated.tangents = {
                std::cos(rotation),
                std::sin(rotation),
                0.0,
                -std::sin(rotation),
                std::cos(rotation),
                0.0,
            };
            TERMIN_QOPT_CHECK(
                solve_contact_friction(rotated.problem(), rotated.solution(), {.cone_facets = facets}).status ==
                QpStatus::Optimal);
            const double physical_difference = std::hypot(rotated.solved_velocity[0] - reference.solved_velocity[0],
                                                          rotated.solved_velocity[1] - reference.solved_velocity[1]);
            // Two arbitrarily rotated regular N-gons can quantize the
            // opposing impulse directions by at most one facet angle relative
            // to each other. Both impulses remain inside the true disk.
            const double polygon_bound = 2.0 * 0.45 * std::sin(std::numbers::pi / static_cast<double>(facets));
            TERMIN_QOPT_CHECK(physical_difference <= polygon_bound + 1e-10);
            TERMIN_QOPT_CHECK(rotated.work[0] <= 1e-12);
        }
    }

    void test_six_contact_support_across_facet_counts() {
        constexpr std::size_t contacts = 6;
        constexpr std::size_t dofs = contacts * 3;
        std::vector<double> mass(dofs * dofs, 0.0);
        std::vector<double> velocity(dofs, 0.0);
        std::vector<double> normals(contacts * dofs, 0.0);
        std::vector<double> tangents(contacts * 2 * dofs, 0.0);
        std::vector<double> targets(contacts, 0.0);
        std::vector<double> normal_impulses(contacts, 1.0);
        std::vector<double> coefficients(contacts, 0.7);
        std::array<std::size_t, contacts> normal_rows{};
        for (std::size_t dof = 0; dof < dofs; ++dof) {
            mass[dof * dofs + dof] = 1.0;
        }
        for (std::size_t contact = 0; contact < contacts; ++contact) {
            const std::size_t base = contact * 3;
            const double angle = 0.17 + 0.31 * static_cast<double>(contact);
            velocity[base] = std::cos(angle);
            velocity[base + 1] = std::sin(angle);
            normals[contact * dofs + base + 2] = 1.0;
            tangents[(contact * 2) * dofs + base] = 1.0;
            tangents[(contact * 2 + 1) * dofs + base + 1] = 1.0;
            normal_rows[contact] = contact;
        }

        for (const std::size_t facets : {6U, 8U, 16U, 32U}) {
            std::vector<double> solved_velocity(dofs, 0.0);
            std::vector<double> tangent_impulses(contacts * 2, 0.0);
            std::vector<double> solved_normal_impulses(contacts, 0.0);
            std::vector<double> work(contacts, 0.0);
            const QpSolveResult result = solve_contact_friction(
                {
                    ConstDenseMatrixView::row_major(mass.data(), dofs, dofs),
                    ConstDenseMatrixView::row_major(nullptr, 0, dofs),
                    {velocity.data(), velocity.size(), 1},
                    ConstDenseMatrixView::row_major(normals.data(), contacts, dofs),
                    {targets.data(), targets.size(), 1},
                    ConstDenseMatrixView::row_major(normals.data(), contacts, dofs),
                    {normal_rows.data(), normal_rows.size()},
                    ConstDenseMatrixView::row_major(tangents.data(), contacts * 2, dofs),
                    {normal_impulses.data(), normal_impulses.size(), 1},
                    {coefficients.data(), coefficients.size(), 1},
                },
                {
                    {solved_velocity.data(), solved_velocity.size(), 1},
                    {tangent_impulses.data(), tangent_impulses.size(), 1},
                    {solved_normal_impulses.data(), solved_normal_impulses.size(), 1},
                    {work.data(), work.size(), 1},
                    {},
                },
                {.cone_facets = facets});
            TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
            TERMIN_QOPT_CHECK(result.iterations < 128);
            TERMIN_QOPT_CHECK(result.active_set_size <= contacts * 2);
            TERMIN_QOPT_CHECK(result.constraint_rank == contacts + result.active_set_size);
            for (std::size_t contact = 0; contact < contacts; ++contact) {
                const std::size_t base = contact * 3;
                TERMIN_QOPT_CHECK(std::hypot(solved_velocity[base], solved_velocity[base + 1]) < 1.0);
                TERMIN_QOPT_CHECK(solved_normal_impulses[contact] >= -1e-10);
                TERMIN_QOPT_CHECK(work[contact] <= 1e-12);
            }
        }
    }

    void test_friction_preserves_normal_nonpenetration() {
        OneContactFixture fixture;
        fixture.mass = {
            1.0,
            0.0,
            -0.5,
            0.0,
            1.0,
            0.0,
            -0.5,
            0.0,
            1.0,
        };
        fixture.coefficient[0] = 10.0;
        const QpSolveResult result = solve_contact_friction(fixture.problem(), fixture.solution());
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(fixture.solved_velocity[2] >= -1e-10);
        TERMIN_QOPT_CHECK(fixture.work[0] <= 1e-12);
    }

    void test_kinematically_locked_tangents_are_noop() {
        OneContactFixture fixture;
        fixture.tangents.fill(0.0);
        const QpSolveResult result = solve_contact_friction(fixture.problem(), fixture.solution());
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(fixture.solved_velocity == fixture.velocity);
        TERMIN_QOPT_CHECK(fixture.tangent_impulse[0] == 0.0);
        TERMIN_QOPT_CHECK(fixture.tangent_impulse[1] == 0.0);
        TERMIN_QOPT_CHECK(fixture.work[0] == 0.0);
    }

    void test_multi_contact_support_redistributes_normal_impulse() {
        const std::array<double, 9> mass{
            1.0,
            0.0,
            0.0,
            0.0,
            1.0,
            0.0,
            0.0,
            0.0,
            1.0,
        };
        const std::array<double, 3> velocity{1.0, 0.0, 0.0};
        const std::array<double, 6> normals{
            0.0,
            1.0,
            -1.0,
            0.0,
            1.0,
            1.0,
        };
        const std::array<double, 12> tangents{
            1.0,
            0.0,
            -1.0,
            0.0,
            0.0,
            0.0,
            1.0,
            0.0,
            -1.0,
            0.0,
            0.0,
            0.0,
        };
        const std::array<double, 2> targets{};
        const std::array<double, 2> normal_impulses{0.5, 0.5};
        const std::array<double, 2> coefficients{0.5, 0.5};
        const std::array<std::size_t, 2> normal_rows{0, 1};
        std::array<double, 3> solved_velocity{};
        std::array<double, 4> tangent_impulses{};
        std::array<double, 2> solved_normal_impulses{};
        std::array<double, 2> work{};

        const QpSolveResult result = solve_contact_friction(
            {
                ConstDenseMatrixView::row_major(mass.data(), 3, 3),
                ConstDenseMatrixView::row_major(nullptr, 0, 3),
                {velocity.data(), velocity.size(), 1},
                ConstDenseMatrixView::row_major(normals.data(), 2, 3),
                {targets.data(), targets.size(), 1},
                ConstDenseMatrixView::row_major(normals.data(), 2, 3),
                {normal_rows.data(), normal_rows.size()},
                ConstDenseMatrixView::row_major(tangents.data(), 4, 3),
                {normal_impulses.data(), normal_impulses.size(), 1},
                {coefficients.data(), coefficients.size(), 1},
            },
            {
                {solved_velocity.data(), solved_velocity.size(), 1},
                {tangent_impulses.data(), tangent_impulses.size(), 1},
                {solved_normal_impulses.data(), solved_normal_impulses.size(), 1},
                {work.data(), work.size(), 1},
                {},
            });
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(std::hypot(tangent_impulses[0], tangent_impulses[2]) > 0.1);
        for (double impulse : solved_normal_impulses) {
            TERMIN_QOPT_CHECK(impulse >= -1e-10);
        }
        TERMIN_QOPT_CHECK(solved_velocity[1] - solved_velocity[2] >= -1e-10);
        TERMIN_QOPT_CHECK(solved_velocity[1] + solved_velocity[2] >= -1e-10);
        TERMIN_QOPT_CHECK(work[0] + work[1] <= 1e-10);
    }

    void test_mixed_support_has_rank_safe_constraints() {
        constexpr std::size_t contacts = 2;
        constexpr std::size_t dofs = 6;
        std::array<double, dofs * dofs> mass{};
        for (std::size_t dof = 0; dof < dofs; ++dof) {
            mass[dof * dofs + dof] = 1.0;
        }
        const std::array<double, dofs> velocity{1.0, 0.0, 0.0, 0.5, 0.0, 0.0};
        // Global unilateral order intentionally differs from friction-contact
        // order. Contact 0 supports; contact 1 begins with zero impulse.
        const std::array<double, contacts * dofs> normals{
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            1.0,
            0.0,
            0.0,
            1.0,
            0.0,
            0.0,
            0.0,
        };
        const std::array<double, contacts * dofs> contact_normals{
            0.0,
            0.0,
            1.0,
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            1.0,
        };
        const std::array<std::size_t, contacts> normal_rows{1, 0};
        const std::array<double, contacts * 2 * dofs> tangents{
            1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0,
        };
        const std::array<double, contacts> targets{};
        const std::array<double, contacts> normal_impulses{1.0, 0.0};
        const std::array<double, contacts> coefficients{0.7, 0.7};
        std::array<double, dofs> solved_velocity{};
        std::array<double, contacts * 2> tangent_impulses{};
        std::array<double, contacts> solved_normal_impulses{};
        std::array<double, contacts> work{};

        const QpSolveResult result = solve_contact_friction(
            {
                ConstDenseMatrixView::row_major(mass.data(), dofs, dofs),
                ConstDenseMatrixView::row_major(nullptr, 0, dofs),
                {velocity.data(), velocity.size(), 1},
                ConstDenseMatrixView::row_major(normals.data(), contacts, dofs),
                {targets.data(), targets.size(), 1},
                ConstDenseMatrixView::row_major(contact_normals.data(), contacts, dofs),
                {normal_rows.data(), normal_rows.size()},
                ConstDenseMatrixView::row_major(tangents.data(), contacts * 2, dofs),
                {normal_impulses.data(), normal_impulses.size(), 1},
                {coefficients.data(), coefficients.size(), 1},
            },
            {
                {solved_velocity.data(), solved_velocity.size(), 1},
                {tangent_impulses.data(), tangent_impulses.size(), 1},
                {solved_normal_impulses.data(), solved_normal_impulses.size(), 1},
                {work.data(), work.size(), 1},
                {},
            });
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(result.iterations < 128);
        TERMIN_QOPT_CHECK(result.constraint_rank == 1 + result.active_set_size);
        TERMIN_QOPT_CHECK(result.constraint_rank <= contacts * 3);
        TERMIN_QOPT_CHECK(std::abs(solved_velocity[2]) < 1e-10);
        TERMIN_QOPT_CHECK(solved_velocity[5] >= -1e-10);
        TERMIN_QOPT_CHECK(solved_normal_impulses[0] >= -1e-10);
        TERMIN_QOPT_CHECK(solved_normal_impulses[1] >= -1e-10);
        TERMIN_QOPT_CHECK(work[0] <= 1e-10);
        TERMIN_QOPT_CHECK(work[1] <= 1e-10);
    }

    void test_invalid_normal_state_is_rejected_transactionally() {
        OneContactFixture fixture;
        fixture.velocity[2] = -0.1;
        fixture.solved_velocity = {7.0, 8.0, 9.0};
        fixture.tangent_impulse = {10.0, 11.0};
        const QpSolveResult result = solve_contact_friction(fixture.problem(), fixture.solution());
        TERMIN_QOPT_CHECK(result.status == QpStatus::InvalidInput);
        TERMIN_QOPT_CHECK(result.diagnostic == QpDiagnostic::InvalidWarmStart);
        TERMIN_QOPT_CHECK(fixture.solved_velocity[0] == 7.0);
        TERMIN_QOPT_CHECK(fixture.tangent_impulse[0] == 10.0);

        OneContactFixture relaxed;
        relaxed.velocity[2] = -1.01e-8;
        const QpSolveResult relaxed_result = solve_contact_friction(
            relaxed.problem(),
            relaxed.solution(),
            {.qp = {.tolerance = {.absolute = 1e-8, .relative = 1e-8}, .active_tolerance = 1e-8}});
        TERMIN_QOPT_CHECK(relaxed_result.status == QpStatus::Optimal);
    }

    void test_roundoff_negative_normal_impulse_is_clamped() {
        OneContactFixture fixture;
        fixture.normal_impulse[0] = -5e-10;
        const QpSolveResult result = solve_contact_friction(fixture.problem(), fixture.solution());
        TERMIN_QOPT_CHECK(result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(fixture.solved_normal_impulse[0] == 0.0);
        TERMIN_QOPT_CHECK(fixture.tangent_impulse[0] == 0.0);
        TERMIN_QOPT_CHECK(fixture.tangent_impulse[1] == 0.0);

        fixture.normal_impulse[0] = -2e-9;
        const QpSolveResult invalid = solve_contact_friction(fixture.problem(), fixture.solution());
        TERMIN_QOPT_CHECK(invalid.status == QpStatus::InvalidInput);
        TERMIN_QOPT_CHECK(invalid.diagnostic == QpDiagnostic::InvalidBounds);

        OneContactFixture relaxed;
        relaxed.normal_impulse[0] = -1.01e-8;
        const QpSolveResult relaxed_result = solve_contact_friction(
            relaxed.problem(),
            relaxed.solution(),
            {.qp = {.tolerance = {.absolute = 1e-8, .relative = 1e-8}, .active_tolerance = 1e-8}});
        TERMIN_QOPT_CHECK(relaxed_result.status == QpStatus::Optimal);
        TERMIN_QOPT_CHECK(relaxed.solved_normal_impulse[0] == 0.0);
    }
} // namespace

int main() {
    TERMIN_QOPT_CHECK(ContactFrictionOptions{}.cone_facets == 6);
    test_no_contacts_skips_friction();
    test_zero_capacity_is_exact_noop();
    test_static_and_sliding_regimes();
    test_bilateral_impulse_balances_contact_momentum();
    test_rotated_tangent_basis();
    test_six_contact_support_across_facet_counts();
    test_friction_preserves_normal_nonpenetration();
    test_kinematically_locked_tangents_are_noop();
    test_multi_contact_support_redistributes_normal_impulse();
    test_mixed_support_has_rank_safe_constraints();
    test_invalid_normal_state_is_rejected_transactionally();
    test_roundoff_negative_normal_impulse_is_clamped();
    return 0;
}
